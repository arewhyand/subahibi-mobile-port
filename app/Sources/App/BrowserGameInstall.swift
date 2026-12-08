import Foundation
import Network

#if os(iOS) && !targetEnvironment(macCatalyst)
final class BrowserGameInstall {
    private static let headerLimit = 16 * 1024
    private static let manifestLimit = 6 * 1024 * 1024
    private static let chunkLimit = 16 * 1024 * 1024
    private static let streamBuffer = 256 * 1024
    private static let lifetime: TimeInterval = 10 * 60

    private struct Request {
        let method: String
        let route: String
        let query: [URLQueryItem]
        let origin: String?
        let length: Int
    }

    private let queue = DispatchQueue(label: "subahibi.browser-install")
    private let token = UUID().uuidString.lowercased()
    private let listener: NWListener
    private let cancellation = NSLock()
    private var cancelled = false
    private let onAddress: (String) -> Void
    private let onProgress: (Int64, Int64) -> Void
    private let onEnd: (GameFolderImport.Installed?, String?) -> Void

    // All session state below belongs to queue.
    private var hostOrigins = Set<String>()
    private var ended = false
    private var idle: DispatchSourceTimer?
    private var lastActivity = ProcessInfo.processInfo.systemUptime
    private var clients: [ObjectIdentifier: NWConnection] = [:]
    private var activeBody: ObjectIdentifier?
    private var stage: GameFolderImport.Stage?
    private var plannedFiles: [Int: GameImportPlan.Item] = [:]
    private var received: [Int: Int64] = [:]
    private var bytes: Int64 = 0
    private var total: Int64 = 0
    private var lastProgress: TimeInterval = 0

    init(address: @escaping (String) -> Void, progress: @escaping (Int64, Int64) -> Void,
         completion: @escaping (GameFolderImport.Installed?, String?) -> Void) throws {
        listener = try NWListener(using: .tcp, on: .any)
        onAddress = address
        onProgress = progress
        onEnd = completion
    }

    func start() {
        queue.async {
            self.listener.stateUpdateHandler = { [weak self] state in
                guard let self, !self.ended else { return }
                switch state {
                case .ready:
                    guard let port = self.listener.port?.rawValue else {
                        self.finish(error: "Could not start the Wi-Fi transfer.")
                        return
                    }
                    let origins = TransferServer.addresses().map { "http://\($0):\(port)" }
                    guard let first = origins.first else {
                        self.finish(error: "Connect your phone to Wi-Fi and start a new transfer.")
                        return
                    }
                    self.hostOrigins = Set(origins)
                    self.onAddress(first + "/" + self.token + "/")
                case .failed:
                    self.finish(error: "Could not start the Wi-Fi transfer. Check Local Network access in Settings.")
                case .cancelled:
                    self.finish()
                default:
                    break
                }
            }
            self.listener.newConnectionHandler = { [weak self] conn in
                guard let self, !self.ended, self.clients.count < 8 else { conn.cancel(); return }
                self.clients[ObjectIdentifier(conn)] = conn
                conn.start(queue: self.queue)
                self.readHeader(conn, buffered: Data())
            }
            let idle = DispatchSource.makeTimerSource(queue: self.queue)
            idle.schedule(deadline: .now() + 5, repeating: .seconds(5))
            idle.setEventHandler { [weak self] in
                guard let self, self.now - self.lastActivity > Self.lifetime else { return }
                self.finish(error: "The Wi-Fi transfer timed out. Start a new transfer and try again.")
            }
            self.idle = idle
            idle.resume()
            self.listener.start(queue: self.queue)
        }
    }

    func stop() {
        cancellation.lock()
        cancelled = true
        cancellation.unlock()
        queue.async { self.finish() }
    }

    private func checkCancelled() throws {
        cancellation.lock()
        let isCancelled = cancelled
        cancellation.unlock()
        if isCancelled { throw CancellationError() }
    }

    private var now: TimeInterval { ProcessInfo.processInfo.systemUptime }

    private func finish(installed: GameFolderImport.Installed? = nil, error: String? = nil, replyingTo client: NWConnection? = nil) {
        guard !ended else { return }
        ended = true
        listener.cancel()
        idle?.cancel()
        idle = nil
        for connection in clients.values where connection !== client { connection.cancel() }
        clients.removeAll()
        stage = nil
        onEnd(installed, error)
    }

    private func close(_ conn: NWConnection) {
        conn.cancel()
        clients.removeValue(forKey: ObjectIdentifier(conn))
    }

    private func reply(_ conn: NWConnection, _ status: Int, _ text: String,
                       type: String = "text/plain; charset=utf-8") {
        reply(conn, status, Data(text.utf8), type: type)
    }

    private func reply(_ conn: NWConnection, _ status: Int, _ body: Data, type: String) {
        let reason = [200: "OK", 400: "Bad Request", 403: "Forbidden", 404: "Not Found",
                      405: "Method Not Allowed", 409: "Conflict", 422: "Unprocessable Content",
                      500: "Internal Server Error"][status] ?? "Error"
        let head = [
            "HTTP/1.1 \(status) \(reason)",
            "Content-Type: \(type)",
            "Content-Length: \(body.count)",
            "Cache-Control: no-store",
            "Referrer-Policy: no-referrer",
            "X-Content-Type-Options: nosniff",
            "Content-Security-Policy: default-src 'none'; script-src 'unsafe-inline'; style-src 'unsafe-inline'; connect-src 'self'; img-src data:; frame-ancestors 'none'; base-uri 'none'",
            "Connection: close"
        ].joined(separator: "\r\n") + "\r\n\r\n"
        conn.send(content: Data(head.utf8) + body, completion: .contentProcessed { [weak self] _ in
            if let self { self.close(conn) } else { conn.cancel() }
        })
    }

    private func readHeader(_ conn: NWConnection, buffered: Data) {
        conn.receive(minimumIncompleteLength: 1, maximumLength: Self.headerLimit) { [weak self] data, _, complete, error in
            guard let self, !self.ended else { conn.cancel(); return }
            var buffer = buffered
            if let data { buffer.append(data) }
            if let separator = buffer.range(of: Data("\r\n\r\n".utf8)), separator.lowerBound <= Self.headerLimit,
               let header = String(data: buffer.prefix(separator.lowerBound), encoding: .utf8) {
                self.handle(conn, header, Data(buffer[separator.upperBound...]))
            } else if complete || error != nil || buffer.count > Self.headerLimit {
                self.close(conn)
            } else {
                self.readHeader(conn, buffered: buffer)
            }
        }
    }

    private func parse(_ header: String) -> Request? {
        let lines = header.components(separatedBy: "\r\n")
        guard let first = lines.first else { return nil }
        let request = first.split(separator: " ")
        guard request.count == 3, request[2] == "HTTP/1.1" || request[2] == "HTTP/1.0",
              request[1].hasPrefix("/"), !request[1].hasPrefix("//"),
              let url = URLComponents(string: "http://subahibi" + String(request[1])),
              url.fragment == nil else { return nil }
        var headers: [String: String] = [:]
        for line in lines.dropFirst() {
            guard let colon = line.firstIndex(of: ":"), colon != line.startIndex else { return nil }
            let key = line[..<colon].lowercased()
            guard headers[key] == nil, key.utf8.allSatisfy({ byte in
                byte == 45 || (97...122).contains(byte) || (48...57).contains(byte)
            }) else { return nil }
            headers[key] = line[line.index(after: colon)...].trimmingCharacters(in: .whitespaces)
        }
        guard headers["transfer-encoding"] == nil, headers["expect"] == nil else { return nil }
        let length = headers["content-length"] ?? "0"
        guard !length.isEmpty, length.utf8.allSatisfy({ (48...57).contains($0) }),
              let count = Int(length), count >= 0 else { return nil }
        return Request(method: String(request[0]), route: url.percentEncodedPath, query: url.queryItems ?? [],
                       origin: headers["origin"], length: count)
    }

    private func handle(_ conn: NWConnection, _ header: String, _ initial: Data) {
        guard let request = parse(header), initial.count <= request.length else {
            return reply(conn, 400, "Invalid transfer request.")
        }
        let prefix = "/" + token + "/"
        guard request.route.hasPrefix(prefix) else { return reply(conn, 404, "Transfer link expired.") }
        if let origin = request.origin, !hostOrigins.contains(origin) {
            return reply(conn, 403, "Open the transfer address directly in your browser.")
        }
        let route = String(request.route.dropFirst(prefix.count))
        lastActivity = now
        if route.isEmpty && request.method == "GET" && request.length == 0 && request.query.isEmpty {
            guard let page = Bundle.main.url(forResource: "game-install", withExtension: "html"),
                  let data = try? Data(contentsOf: page) else {
                reply(conn, 500, "The installer page could not be loaded.")
                return finish(error: "The installer page could not be loaded.", replyingTo: conn)
            }
            return reply(conn, 200, data, type: "text/html; charset=utf-8")
        }
        guard request.method == "POST" else { return reply(conn, 405, "Method not allowed.") }
        if route == "cancel" && request.length == 0 {
            reply(conn, 200, "Transfer canceled.")
            return finish(replyingTo: conn)
        }
        guard activeBody == nil else { return reply(conn, 409, "Another file is still being received.") }
        do {
            try checkCancelled()
            switch route {
            case "manifest" where stage == nil:
                guard request.query.isEmpty, request.length >= 2, request.length <= Self.manifestLimit else {
                    return reply(conn, 400, "The folder listing is too large or invalid.")
                }
                receiveManifest(conn, initial: initial, length: request.length)
            case "file":
                try receiveFile(conn, request: request, initial: initial)
            case "finish" where request.length == 0 && request.query.isEmpty:
                try promote(conn)
            default:
                reply(conn, 404, "Start a file transfer first.")
            }
        } catch is CancellationError {
            reply(conn, 409, "Transfer canceled.")
            finish(replyingTo: conn)
        } catch {
            reply(conn, 422, error.localizedDescription)
            finish(error: error.localizedDescription, replyingTo: conn)
        }
    }

    private func receive(_ conn: NWConnection, remaining: Int, data: Data,
                         consume: @escaping (Data) throws -> Void, done: @escaping (Error?) -> Void) {
        guard !ended else { return done(CancellationError()) }
        do {
            try checkCancelled()
            guard data.count <= remaining else { throw GameImportPlan.Failure.invalid("The browser sent more bytes than expected.") }
            if !data.isEmpty { try consume(data); lastActivity = now }
            let outstanding = remaining - data.count
            if outstanding == 0 { return done(nil) }
            conn.receive(minimumIncompleteLength: 1, maximumLength: min(outstanding, Self.streamBuffer)) {
                [weak self] bytes, _, complete, error in
                guard let self else { conn.cancel(); return }
                let incoming = bytes ?? Data()
                if error != nil || (complete && incoming.count < outstanding) {
                    done(GameImportPlan.Failure.invalid("The Wi-Fi transfer was interrupted."))
                    return
                }
                self.receive(conn, remaining: outstanding, data: incoming, consume: consume, done: done)
            }
        } catch { done(error) }
    }

    private func receiveManifest(_ conn: NWConnection, initial: Data, length: Int) {
        activeBody = ObjectIdentifier(conn)
        var body = Data()
        receive(conn, remaining: length, data: initial, consume: { body.append($0) }) { [weak self] error in
            guard let self, !self.ended else { return }
            self.activeBody = nil
            do {
                if let error { throw error }
                let decoded = try JSONDecoder().decode([ManifestEntry].self, from: body)
                let plan = try GameImportPlan.inspect(decoded.enumerated().map { index, value in
                    GameImportPlan.Item(index: index, path: value.path, size: value.size)
                })
                try self.checkCancelled()
                let stage = try GameFolderImport.Stage(bytes: plan.bytes)
                stage.skippedSaves = plan.skippedSaves
                self.stage = stage
                self.total = plan.bytes
                self.plannedFiles = Dictionary(uniqueKeysWithValues: plan.files.map { ($0.index, $0) })
                self.onProgress(0, plan.bytes)
                self.reply(conn, 200, plan.edition + "\n" + plan.files.map { String($0.index) }.joined(separator: ","))
            } catch {
                self.reply(conn, 422, error.localizedDescription)
                self.finish(error: error.localizedDescription, replyingTo: conn)
            }
        }
    }

    private struct ManifestEntry: Decodable {
        let path: String
        let size: Int64

        init(from decoder: Decoder) throws {
            var fields = try decoder.unkeyedContainer()
            path = try fields.decode(String.self)
            size = try fields.decode(Int64.self)
            guard fields.isAtEnd else { throw GameImportPlan.Failure.invalidPath }
        }
    }

    private func receiveFile(_ conn: NWConnection, request: Request, initial: Data) throws {
        guard let stage, request.query.count == 2,
              let index = request.query.first(where: { $0.name == "index" })?.value.flatMap({ Int($0) }),
              let offset = request.query.first(where: { $0.name == "offset" })?.value.flatMap({ Int64($0) }),
              let file = plannedFiles[index], offset == received[index, default: 0], offset >= 0 && offset <= file.size,
              received[index] != file.size, request.length <= Self.chunkLimit,
              Int64(request.length) <= file.size - offset,
              request.length > 0 || file.size == 0 else {
            throw GameImportPlan.Failure.invalid("The browser and phone disagree about the file position.")
        }
        let destination = try stage.destination(file.path)
        if offset == 0 {
            guard !FileManager.default.fileExists(atPath: destination.path),
                  FileManager.default.createFile(atPath: destination.path, contents: nil) else {
                throw GameImportPlan.Failure.incomplete(file.path)
            }
        }
        let output = try FileHandle(forWritingTo: destination)
        do {
            guard try output.seekToEnd() == UInt64(offset) else { throw GameImportPlan.Failure.incomplete(file.path) }
        } catch {
            try? output.close()
            throw error
        }
        activeBody = ObjectIdentifier(conn)
        var streamed: Int64 = 0
        receive(conn, remaining: request.length, data: initial, consume: { data in
            try output.write(contentsOf: data)
            streamed += Int64(data.count)
            if self.now - self.lastProgress > 0.20 {
                self.lastProgress = self.now
                self.onProgress(self.bytes + streamed, self.total)
            }
        }) { [weak self] error in
            defer { try? output.close() }
            guard let self, !self.ended else { return }
            self.activeBody = nil
            do {
                if let error { throw error }
                if offset + streamed == file.size { try output.synchronize() }
                try output.close()
                self.received[index] = offset + streamed
                self.bytes += streamed
                self.onProgress(self.bytes, self.total)
                self.reply(conn, 200, "OK")
            } catch {
                self.reply(conn, 422, error.localizedDescription)
                self.finish(error: error.localizedDescription, replyingTo: conn)
            }
        }
    }

    private func promote(_ conn: NWConnection) throws {
        guard let stage, plannedFiles.allSatisfy({ received[$0.key] == $0.value.size }) else {
            throw GameImportPlan.Failure.invalid("Some game files are still missing.")
        }
        let installed = try stage.promote(checkCancelled: checkCancelled)
        let message = installed.skippedSaves
            ? "Installed. Use Save Transfers on your phone to review any skipped saves or progress."
            : "Installed. You can close this page and press Play on your phone."
        reply(conn, 200, message)
        finish(installed: installed, replyingTo: conn)
    }
}
#endif
