import Foundation

#if os(iOS) && !targetEnvironment(macCatalyst)
/// A seekable ZIP directory reader. Only allowlisted resources are expanded
/// and the native decoder checks each selected payload's exact length and CRC.
final class GameZIPArchive {
    private typealias Failure = GameImportPlan.Failure

    private struct Entry {
        let item: GameImportPlan.Item
        let name: Data
        let method: Int32
        let flags: UInt16
        let checksum: UInt32
        let compressed: UInt64
        let offset: UInt64
    }

    private struct CentralDirectory {
        let offset: UInt64
        let size: UInt64
        let count: Int
    }

    private final class ExtractionProgress {
        let report: (Int64) -> Void
        init(_ report: @escaping (Int64) -> Void) { self.report = report }
    }

    private let source: URL
    private let input: FileHandle
    private let size: UInt64
    private var entries: [Entry] = []
    private var dataOffsets: [UInt64] = []

    var items: [GameImportPlan.Item] { entries.map(\.item) }

    init(_ source: URL) throws {
        self.source = source
        guard let input = try? FileHandle(forReadingFrom: source) else { throw Failure.localZIP }
        do { size = try input.seekToEnd() }
        catch { try? input.close(); throw Failure.localZIP }
        self.input = input
        let directory = try locateDirectory()
        entries = try readDirectory(directory)
        dataOffsets = try locatePayloads(directory)
    }

    deinit { try? input.close() }

    func extract(index: Int, to target: URL, progress: (Int64) -> Void) throws {
        let entry = entries[index]
        let status = withoutActuallyEscaping(progress) { callback in
            let box = ExtractionProgress(callback)
            return withExtendedLifetime(box) {
                source.path.withCString { from in
                    target.path.withCString { to in
                        Subahibi_ExtractZIPEntry(from, dataOffsets[index], entry.compressed,
                            to, UInt64(entry.item.size), entry.checksum, entry.method,
                            { context, bytes in
                                guard let context, !Task.isCancelled else { return 1 }
                                Unmanaged<ExtractionProgress>.fromOpaque(context).takeUnretainedValue().report(Int64(bytes))
                                return 0
                            }, Unmanaged.passUnretained(box).toOpaque())
                    }
                }
            }
        }
        switch status {
        case Int32(SUBAHIBI_ZIP_OK): return
        case Int32(SUBAHIBI_ZIP_CANCELLED): throw CancellationError()
        case Int32(SUBAHIBI_ZIP_SPACE): throw Failure.notEnoughSpace
        case Int32(SUBAHIBI_ZIP_SOURCE): throw Failure.localZIP
        case Int32(SUBAHIBI_ZIP_INVALID): throw Failure.invalidZIP
        default: throw Failure.incomplete(entry.item.path)
        }
    }

    private func read(_ offset: UInt64, _ length: Int) throws -> Data {
        guard offset <= size, UInt64(length) <= size - offset else { throw Failure.invalidZIP }
        do {
            try input.seek(toOffset: offset)
            if length == 0 { return Data() }
            var data = Data()
            while data.count < length {
                guard let next = try input.read(upToCount: length - data.count), !next.isEmpty else {
                    throw Failure.invalidZIP
                }
                data.append(next)
            }
            return data
        } catch let error as Failure {
            throw error
        } catch {
            throw Failure.localZIP
        }
    }

    private func locateDirectory() throws -> CentralDirectory {
        let tailSize = Int(min(size, 22 + 65_535))
        guard tailSize >= 22 else { throw Failure.invalidZIP }
        let tail = try read(size - UInt64(tailSize), tailSize)
        for index in stride(from: tailSize - 22, through: 0, by: -1) {
            guard tail.zip32(index) == 0x0605_4b50,
                  index + 22 + Int(tail.zip16(index + 20)) == tailSize else { continue }
            guard tail.zip16(index + 4) == 0, tail.zip16(index + 6) == 0,
                  tail.zip16(index + 8) == tail.zip16(index + 10) else { throw Failure.invalidZIP }
            let endRecord = size - UInt64(tailSize - index)
            var count = UInt64(tail.zip16(index + 10))
            var length = UInt64(tail.zip32(index + 12))
            var offset = UInt64(tail.zip32(index + 16))
            var directoryEnd = endRecord
            if count == 0xffff || length == 0xffff_ffff || offset == 0xffff_ffff {
                guard endRecord >= 20 else { throw Failure.invalidZIP }
                let locator = try read(endRecord - 20, 20)
                guard locator.zip32(0) == 0x0706_4b50, locator.zip32(4) == 0, locator.zip32(16) == 1 else {
                    throw Failure.invalidZIP
                }
                let zip64Offset = locator.zip64(8)
                guard zip64Offset <= endRecord - 20, endRecord - 20 - zip64Offset >= 56 else { throw Failure.invalidZIP }
                let wide = try read(zip64Offset, 56)
                guard wide.zip32(0) == 0x0606_4b50, wide.zip64(4) == endRecord - 20 - zip64Offset - 12,
                      wide.zip32(16) == 0, wide.zip32(20) == 0, wide.zip64(24) == wide.zip64(32) else {
                    throw Failure.invalidZIP
                }
                count = wide.zip64(32)
                length = wide.zip64(40)
                offset = wide.zip64(48)
                directoryEnd = zip64Offset
            }
            guard count > 0, count <= UInt64(GameImportPlan.fileLimit) else { throw Failure.tooLarge }
            guard offset <= directoryEnd, length <= directoryEnd - offset, length >= 46 * count else {
                throw Failure.invalidZIP
            }
            return CentralDirectory(offset: offset, size: length, count: Int(count))
        }
        throw Failure.invalidZIP
    }

    private func readDirectory(_ directory: CentralDirectory) throws -> [Entry] {
        var entries: [Entry] = []
        var cursor = directory.offset
        let limit = directory.offset + directory.size
        for index in 0..<directory.count {
            try Task.checkCancellation()
            guard limit - cursor >= 46 else { throw Failure.invalidZIP }
            let row = try read(cursor, 46)
            guard row.zip32(0) == 0x0201_4b50, row.zip16(34) == 0 || row.zip16(34) == 0xffff else {
                throw Failure.invalidZIP
            }
            let flags = row.zip16(8)
            let method = Int32(row.zip16(10))
            guard flags & ~0x080e == 0, method == 0 || method == 8 else { throw Failure.invalidZIP }
            let nameLength = Int(row.zip16(28)), extraLength = Int(row.zip16(30)), commentLength = Int(row.zip16(32))
            let next = cursor + 46 + UInt64(nameLength + extraLength + commentLength)
            guard nameLength > 0, nameLength <= 1024, next <= limit else { throw Failure.invalidZIP }
            let rawName = try read(cursor + 46, nameLength)
            let extra = try read(cursor + 46 + UInt64(nameLength), extraLength)
            let zip64 = try zip64Extra(extra)
            cursor = next
            let name = String(data: rawName, encoding: .utf8) ??
                (flags & 0x0800 == 0 ? String(data: rawName, encoding: .shiftJIS)
                    ?? String(data: rawName, encoding: .isoLatin1) : nil)
            guard let name else { throw Failure.invalidPath }
            let attributes = row.zip32(38)
            let mode = attributes >> 16 & 0xf000
            guard mode == 0 || mode == 0x4000 || mode == 0x8000, attributes & 0x0400 == 0 else {
                throw Failure.linkedFile
            }
            let isDirectory = name.hasSuffix("/") || name.hasSuffix("\\") || mode == 0x4000 || attributes & 16 != 0
            _ = try GameImportPlan.components(name, directory: isDirectory)
            var wideIndex = 0
            func number(_ value: UInt32) throws -> UInt64 {
                if value != UInt32.max { return UInt64(value) }
                guard let zip64, zip64.count >= wideIndex + 8 else { throw Failure.invalidZIP }
                defer { wideIndex += 8 }
                return zip64.zip64(wideIndex)
            }
            let size = try number(row.zip32(24))
            let compressed = try number(row.zip32(20))
            let offset = try number(row.zip32(42))
            if row.zip16(34) == 0xffff {
                guard let zip64, zip64.count >= wideIndex + 4, zip64.zip32(wideIndex) == 0 else {
                    throw Failure.invalidZIP
                }
            }
            guard size <= UInt64(GameImportPlan.byteLimit), offset < directory.offset,
                  compressed <= directory.offset - offset, !isDirectory || size == 0,
                  method != 0 || size == compressed else { throw Failure.invalidZIP }
            let item = GameImportPlan.Item(index: index, path: name, size: Int64(size), directory: isDirectory)
            entries.append(Entry(item: item, name: rawName, method: method, flags: flags,
                                 checksum: row.zip32(16), compressed: compressed, offset: offset))
        }
        guard cursor == limit else { throw Failure.invalidZIP }
        return entries
    }

    private func zip64Extra(_ data: Data) throws -> Data? {
        var found: Data?
        var index = 0
        while index < data.count {
            guard data.count - index >= 4 else { throw Failure.invalidZIP }
            let type = data.zip16(index), length = Int(data.zip16(index + 2))
            index += 4
            guard length <= data.count - index else { throw Failure.invalidZIP }
            if type == 1 {
                guard found == nil else { throw Failure.invalidZIP }
                found = data.subdata(in: index..<(index + length))
            }
            // The ASi Unix and PKWARE Unix extensions can encode a
            // linked destination independently of the external mode.
            if type == 0x756e || (type == 0x000d && length > 12) { throw Failure.linkedFile }
            index += length
        }
        return found
    }

    private func locatePayloads(_ directory: CentralDirectory) throws -> [UInt64] {
        let ordered = entries.sorted { $0.offset < $1.offset }
        var offsets = [UInt64](repeating: 0, count: entries.count)
        for (position, entry) in ordered.enumerated() {
            try Task.checkCancellation()
            let limit = position + 1 < ordered.count ? ordered[position + 1].offset : directory.offset
            guard limit - entry.offset >= 30 else { throw Failure.invalidZIP }
            let local = try read(entry.offset, 30)
            guard local.zip32(0) == 0x0403_4b50, local.zip16(6) == entry.flags,
                  local.zip16(8) == UInt16(entry.method), Int(local.zip16(26)) == entry.name.count else {
                throw Failure.invalidZIP
            }
            let nameOffset = entry.offset + 30
            let extraOffset = nameOffset + UInt64(entry.name.count)
            let extraLength = Int(local.zip16(28))
            let start = extraOffset + UInt64(extraLength)
            guard start <= limit, entry.compressed <= limit - start,
                  try read(nameOffset, entry.name.count) == entry.name else { throw Failure.invalidZIP }
            let zip64 = try zip64Extra(read(extraOffset, extraLength))
            if entry.flags & 8 == 0 {
                var wideIndex = 0
                func number(_ value: UInt32) throws -> UInt64 {
                    if value != UInt32.max { return UInt64(value) }
                    guard let zip64, zip64.count >= wideIndex + 8 else { throw Failure.invalidZIP }
                    defer { wideIndex += 8 }
                    return zip64.zip64(wideIndex)
                }
                guard local.zip32(14) == entry.checksum, try number(local.zip32(22)) == UInt64(entry.item.size),
                      try number(local.zip32(18)) == entry.compressed else { throw Failure.invalidZIP }
            } else {
                let descriptorStart = start + entry.compressed
                let descriptor = try read(descriptorStart, Int(min(limit - descriptorStart, 24)))
                guard descriptorMatches(descriptor, entry: entry) else { throw Failure.invalidZIP }
            }
            offsets[entry.item.index] = start
        }
        return offsets
    }

    private func descriptorMatches(_ data: Data, entry: Entry) -> Bool {
        for start in [0, 4] {
            if data.count < start + 12 || (start == 4 && data.zip32(0) != 0x0807_4b50)
                || data.zip32(start) != entry.checksum { continue }
            if UInt64(data.zip32(start + 4)) == entry.compressed,
               Int64(data.zip32(start + 8)) == entry.item.size { return true }
            if data.count >= start + 20, data.zip64(start + 4) == entry.compressed,
               data.zip64(start + 12) == UInt64(entry.item.size) { return true }
        }
        return false
    }
}

private extension Data {
    func zip16(_ index: Int) -> UInt16 {
        UInt16(self[index]) | UInt16(self[index + 1]) << 8
    }

    func zip32(_ index: Int) -> UInt32 {
        UInt32(zip16(index)) | UInt32(zip16(index + 2)) << 16
    }

    func zip64(_ index: Int) -> UInt64 {
        UInt64(zip32(index)) | UInt64(zip32(index + 4)) << 32
    }
}
#endif
