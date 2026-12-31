import Darwin
import Foundation

/// One reader and one writer, confined to the serial queue except for closing stdin.
/// Nonblocking writes let a lock interrupt even a full pipe (for example a large note).
private final class PipeChannel: @unchecked Sendable {
    private let writer: FileHandle
    private let reader: FileHandle
    private let queue = DispatchQueue(label: "prokyon.helper-io", qos: .userInitiated)
    private let gate = NSLock()
    private var closed = false

    init(input: Pipe, output: Pipe) throws {
        writer = input.fileHandleForWriting
        reader = output.fileHandleForReading
        let fd = writer.fileDescriptor
        guard fcntl(fd, F_SETNOSIGPIPE, 1) == 0, fcntl(fd, F_SETFL, O_NONBLOCK) == 0,
              fcntl(reader.fileDescriptor, F_SETFL, O_NONBLOCK) == 0 else {
            throw SessionError.unavailable
        }
    }

    func closeInput() {
        gate.withLock {
            guard !closed else { return }
            closed = true
            try? writer.close()
        }
    }

    func exchange(_ frame: Data, completion: @escaping (Result<Reply, Error>) -> Void) {
        queue.async {
            completion(Result {
                try self.write(frame)
                let data = try self.readLine()
                return try JSONDecoder().decode(Reply.self, from: data)
            })
        }
    }

    private func write(_ data: Data) throws {
        try data.withUnsafeBytes { bytes in
            guard let start = bytes.baseAddress else { throw SessionError.protocolError }
            var offset = 0
            while offset < bytes.count {
                let count: Int = try gate.withLock {
                    guard !closed else { throw CancellationError() }
                    return Darwin.write(writer.fileDescriptor, start.advanced(by: offset), bytes.count - offset)
                }
                if count > 0 {
                    offset += count
                } else if count < 0 && (errno == EAGAIN || errno == EINTR) {
                    usleep(5_000)
                } else {
                    throw SessionError.disconnected
                }
            }
        }
    }

    private func readLine() throws -> Data {
        var line = Data()
        var buffer = [UInt8](repeating: 0, count: 16_384)
        var fd = pollfd(fd: reader.fileDescriptor, events: Int16(POLLIN), revents: 0)
        while !gate.withLock({ closed }) {
            let ready = poll(&fd, 1, 100)
            if ready == 0 || (ready < 0 && errno == EINTR) { continue }
            guard ready > 0 else { throw SessionError.disconnected }
            let count = Darwin.read(fd.fd, &buffer, buffer.count)
            if count < 0 && (errno == EINTR || errno == EAGAIN) { continue }
            guard count > 0 else { throw SessionError.disconnected }
            guard line.count + count <= 32 * 1_048_576 else { throw SessionError.protocolError }
            if let end = buffer[..<count].firstIndex(of: 10) {
                guard end == count - 1 else { throw SessionError.protocolError }
                line.append(contentsOf: buffer[..<end])
                return line
            }
            line.append(contentsOf: buffer[..<count])
        }
        throw CancellationError()
    }
}

@MainActor
final class HelperSession {
    nonisolated static var bundledExecutable: URL {
        Bundle.main.bundleURL.appendingPathComponent("Contents/Helpers/prokyon-vault")
    }

    private let process = Process()
    private let channel: PipeChannel
    private var waiters: [CheckedContinuation<Bool, Never>] = []
    private var inFlight = false
    private var stopping = false
    private var cleanExit: Bool?
    var onExit: (() -> Void)?
    var running: Bool { !stopping && cleanExit == nil && process.isRunning }

    init(executable: URL) throws {
        let input = Pipe()
        let output = Pipe()
        channel = try PipeChannel(input: input, output: output)
        process.executableURL = executable
        process.arguments = []
        process.standardInput = input
        process.standardOutput = output
        process.standardError = FileHandle.nullDevice
        process.terminationHandler = { [weak self] child in
            let success = child.terminationReason == .exit && child.terminationStatus == 0
            Task { @MainActor in self?.didExit(cleanly: success) }
        }
        try process.run()
    }

    func request(_ frame: Data) async throws -> Reply {
        guard running, !inFlight else { throw SessionError.unavailable }
        inFlight = true
        defer { inFlight = false }
        return try await withCheckedThrowingContinuation { continuation in
            channel.exchange(frame) { result in continuation.resume(with: result) }
        }
    }

    private func didExit(cleanly: Bool) {
        cleanExit = cleanly
        // A final response (notably init) may still be buffered on stdout.
        for waiter in waiters { waiter.resume(returning: cleanly) }
        waiters.removeAll()
        onExit?()
    }

    /// init is one-shot. Let it finish normally after its reply.
    func finishCreation() async -> Bool {
        channel.closeInput()
        Task { [weak self] in
            try? await Task.sleep(for: .seconds(5))
            if let self, self.running { self.stop() }
        }
        return await waitForExit()
    }

    func stop() {
        guard !stopping else { return }
        stopping = true
        channel.closeInput()
        guard process.isRunning else { return }
        process.terminate()
        Task { [self] in
            try? await Task.sleep(for: .seconds(2))
            // Escalate only for our own unresponsive child.
            if cleanExit == nil && process.isRunning {
                _ = Darwin.kill(process.processIdentifier, SIGKILL)
            }
        }
    }

    @discardableResult
    func waitForExit() async -> Bool {
        if let cleanExit { return cleanExit }
        return await withCheckedContinuation { waiters.append($0) }
    }
}
