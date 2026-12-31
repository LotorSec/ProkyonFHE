import Foundation

enum VaultAction: String {
    case create = "New vault"
    case unlock = "Open existing"
}

enum Rules {
    static let textLimit = 1_048_576
    static let starterFolders = ["Documents", "Photos", "Videos", "Projects", "Receipts", "IDs & records"]

    static func password(_ value: String, creating: Bool) -> Bool {
        !value.allSatisfy(\.isWhitespace) && value.utf8.count <= 255 &&
        !value.utf8.contains(where: { $0 == 0 || $0 == 10 || $0 == 13 }) &&
        (!creating || value.unicodeScalars.count >= 15)
    }

    static func matches(_ first: String, _ second: String) -> Bool {
        // Swift String equality normalizes Unicode. A password is a sequence of bytes.
        first.utf8.elementsEqual(second.utf8)
    }

    static func name(_ value: String) -> Bool {
        value.utf8.count <= 175 && existingName(value)
    }

    static func existingName(_ value: String) -> Bool {
        let lower = value.lowercased()
        guard !lower.hasPrefix("gocryptfs."), !lower.hasSuffix(".pqkey"),
              !lower.hasSuffix(".identity"), !lower.hasSuffix(".prokyon-key") else { return false }
        return !value.isEmpty && !value.hasPrefix(".") && !value.contains("/") &&
            value.utf8.count <= 255 && !value.allSatisfy(\.isWhitespace) &&
            !value.unicodeScalars.contains(where: { $0.properties.generalCategory == .control }) &&
            value.rangeOfCharacter(from: .newlines) == nil
    }

    static func note(_ value: String) -> Bool {
        let lower = value.lowercased()
        return name(value) && (lower.hasSuffix(".txt") || lower.hasSuffix(".md") || lower.hasSuffix(".markdown"))
    }
}

struct UnlockThrottle {
    private(set) var failures = 0
    private var nextAttempt: TimeInterval = 0

    mutating func failed(at now: TimeInterval) {
        failures = min(6, failures + 1)
        nextAttempt = now + min(60, pow(2, Double(failures)))
    }

    func remaining(at now: TimeInterval) -> Int {
        Int(ceil(max(0, nextAttempt - now)))
    }
}

struct Entry: Codable, Identifiable, Hashable {
    let name: String
    let folder: Bool
    let size: Int64
    var id: String { name }

    static func ordered(_ entries: [Entry]) -> [Entry] {
        entries.sorted {
            if $0.folder != $1.folder { return $0.folder }
            return $0.name.localizedStandardCompare($1.name) == .orderedAscending
        }
    }
}

struct Request: Encodable {
    let op: String
    var parent: String?
    var password: String?
    var dir: [String]?
    var name: String?
    var path: String?
    var text: String?
    var revision: String?
    var source: SelectedFolder.SourceIdentity?

    func frame() throws -> Data {
        var data = try JSONEncoder().encode(self)
        data.append(10)
        return data
    }
}

struct Reply: Decodable {
    let ok: Bool
    let entries: [Entry]?
    let error: String?
    var text: String?
    var revision: String?

    // Only the helper’s short, user-facing messages belong in the interface.
    // Never log a response, raw exception, request or path.
    func explanation(_ fallback: String) -> String {
        guard let error, !error.isEmpty, error.utf8.count <= 200,
              !error.contains("/"), error.rangeOfCharacter(from: .controlCharacters) == nil else {
            return fallback
        }
        return error
    }

    func listing() throws -> [Entry] {
        guard ok, let entries else { throw SessionError.protocolError }
        let visible = entries.filter { !$0.name.hasPrefix(".") }
        guard visible.allSatisfy({ Rules.existingName($0.name) && $0.size >= 0 }),
              Set(visible.map(\.name)).count == visible.count else { throw SessionError.protocolError }
        return Entry.ordered(visible)
    }
}

enum SessionError: Error {
    case protocolError, unavailable, disconnected
}

enum TransferDirection { case send, export }

struct TransferReport {
    let direction: TransferDirection
    let total: Int
    var copied = 0
    var verified = 0
    var attempted = 0
    var issue: String?

    var failed: Int { total - copied }
    var complete: Bool { copied == total && verified == total }

    func message(interrupted: Bool = false) -> String {
        let operation = direction == .send ? "sent" : "exported as readable files"
        var result = "\(copied) of \(total) \(operation). \(verified) verified by name and size."
        if interrupted {
            result += " Transfer stopped. Check the destination for any unfinished copies."
        } else if failed > 0 {
            result += " \(failed) skipped or failed."
        }
        if copied > verified { result += " \(copied - verified) copies couldn’t be verified." }
        if !interrupted, let issue { result += " " + issue }
        result += direction == .send ? " Originals kept on this Mac." : " Originals kept in the vault."
        return result
    }
}
