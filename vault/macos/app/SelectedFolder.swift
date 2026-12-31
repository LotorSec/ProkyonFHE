import Darwin
import Foundation

/// An in-memory selection from NSOpenPanel. Never archived or restored.
struct SelectedFolder: Equatable {
    enum Problem: Error { case unavailable, changed, unsafe, tooManyItems }
    static let watchLimit = 500
    private static let downloadSuffixes = [".part", ".crdownload"]

    private struct Identity: Equatable {
        let device: dev_t
        let inode: ino_t

        init(_ info: stat) {
            device = info.st_dev
            inode = info.st_ino
        }
    }

    struct LocalFile: Identifiable, Equatable {
        let entry: Entry
        fileprivate let inode: ino_t
        fileprivate let device: dev_t
        fileprivate let modified: timespec
        var id: String { entry.name }

        fileprivate init(name: String, info: stat) {
            entry = Entry(name: name, folder: false, size: info.st_size)
            inode = info.st_ino
            device = info.st_dev
            modified = info.st_mtimespec
        }

        static func == (lhs: LocalFile, rhs: LocalFile) -> Bool {
            lhs.entry == rhs.entry && lhs.inode == rhs.inode && lhs.device == rhs.device &&
            lhs.modified.tv_sec == rhs.modified.tv_sec && lhs.modified.tv_nsec == rhs.modified.tv_nsec
        }
    }

    let url: URL
    private let identity: Identity

    init(_ url: URL) throws {
        guard url.isFileURL, url.path.hasPrefix("/"),
              !url.pathComponents.contains(where: {
                  $0.caseInsensitiveCompare(".prokyon-vault") == .orderedSame || $0 == ".."
              }) else { throw Problem.unsafe }
        let fd = try Self.openDirectory(url)
        defer { close(fd) }
        self.url = url
        identity = try Self.directoryIdentity(fd)
    }

    private static func openDirectory(_ url: URL) throws -> Int32 {
        let fd = url.withUnsafeFileSystemRepresentation { path in
            guard let path else { return Int32(-1) }
            return Darwin.open(path, O_RDONLY | O_DIRECTORY | O_NOFOLLOW_ANY | O_CLOEXEC)
        }
        guard fd >= 0 else { throw Problem.unavailable }
        return fd
    }

    private static func directoryIdentity(_ fd: Int32) throws -> Identity {
        var info = stat()
        guard fstat(fd, &info) == 0 else { throw Problem.unavailable }
        return Identity(info)
    }

    private func checkedDirectory() throws -> Int32 {
        let fd = try Self.openDirectory(url)
        guard (try? Self.directoryIdentity(fd)) == identity else {
            close(fd)
            throw Problem.changed
        }
        return fd
    }

    func validate() throws {
        close(try checkedDirectory())
    }

    private func regularFile(_ name: String, in fd: Int32) -> LocalFile? {
        guard Rules.existingName(name) else { return nil }
        var info = stat()
        guard fstatat(fd, name, &info, AT_SYMLINK_NOFOLLOW) == 0,
              info.st_mode & S_IFMT == S_IFREG,
              info.st_nlink == 1, info.st_flags & UInt32(UF_HIDDEN) == 0 else { return nil }
        return LocalFile(name: name, info: info)
    }

    func files() throws -> [LocalFile] {
        try scan().files
    }

    func scan(watching: Bool = false) throws -> (files: [LocalFile], downloading: Set<String>) {
        let fd = try checkedDirectory()
        guard let directory = fdopendir(fd) else {
            close(fd)
            throw Problem.unavailable
        }
        defer { closedir(directory) }
        var files: [LocalFile] = []
        var seen = Set<String>()
        var downloading = Set<String>()
        var count = 0
        while true {
            try Task.checkCancellation()
            errno = 0
            guard let item = readdir(directory) else {
                guard errno == 0 else { throw Problem.unavailable }
                break
            }
            let length = Int(item.pointee.d_namlen)
            let name = withUnsafeBytes(of: item.pointee.d_name) {
                String(bytes: $0.prefix(length), encoding: .utf8)
            }
            if watching, name != ".", name != ".." {
                count += 1
                guard count <= Self.watchLimit else { throw Problem.tooManyItems }
                // Even hidden or overlong sidecar names can indicate an unfinished download.
                if let lower = name?.lowercased(),
                   let suffix = Self.downloadSuffixes.first(where: { lower.hasSuffix($0) }) {
                    downloading.insert(String(lower.dropLast(suffix.count)))
                }
            }
            guard let name, Rules.name(name), let file = regularFile(name, in: fd) else { continue }
            guard seen.insert(name).inserted else { throw Problem.unsafe }
            files.append(file)
        }
        return (files.sorted { $0.id.localizedStandardCompare($1.id) == .orderedAscending }, downloading)
    }

    struct SourceIdentity: Encodable {
        let folderDevice: dev_t
        let folderInode: ino_t
        let device: dev_t
        let inode: ino_t
        let size: Int64
        let seconds: Int
        let nanos: Int
    }

    func identity(for file: LocalFile) -> SourceIdentity {
        SourceIdentity(folderDevice: identity.device, folderInode: identity.inode,
                       device: file.device, inode: file.inode, size: file.entry.size,
                       seconds: file.modified.tv_sec, nanos: file.modified.tv_nsec)
    }

    func importPath(for file: LocalFile, automatic: Bool = false) throws -> String {
        let fd = try checkedDirectory()
        defer { close(fd) }
        guard regularFile(file.id, in: fd) == file else { throw Problem.changed }
        if automatic {
            guard file.entry.size > 0 else { throw Problem.changed }
            var info = stat()
            for suffix in Self.downloadSuffixes {
                guard fstatat(fd, file.id + suffix, &info, AT_SYMLINK_NOFOLLOW) != 0,
                      errno == ENOENT else { throw Problem.changed }
            }
        }
        return url.appendingPathComponent(file.id, isDirectory: false).path
    }

    func exportPath(for entry: Entry) throws -> String {
        guard !entry.folder, Rules.existingName(entry.name) else { throw Problem.unsafe }
        let fd = try checkedDirectory()
        defer { close(fd) }
        // Even dangling symlinks count as collisions. The helper must also create exclusively.
        var info = stat()
        guard fstatat(fd, entry.name, &info, AT_SYMLINK_NOFOLLOW) != 0,
              errno == ENOENT else { throw Problem.unsafe }
        return url.appendingPathComponent(entry.name, isDirectory: false).path
    }

    func matchesExport(_ entry: Entry) -> Bool {
        guard let fd = try? checkedDirectory() else { return false }
        defer { close(fd) }
        return regularFile(entry.name, in: fd)?.entry == entry
    }
}

struct TransferPlan {
    let direction: TransferDirection
    let directory: [String]
    let folder: SelectedFolder
    let entries: [Entry]
    let sources: [String: SelectedFolder.LocalFile]

    init(sending files: [SelectedFolder.LocalFile], from folder: SelectedFolder, to directory: [String]) {
        direction = .send
        self.directory = directory
        self.folder = folder
        entries = files.map(\.entry)
        sources = Dictionary(uniqueKeysWithValues: files.map { ($0.id, $0) })
    }

    init(exporting entries: [Entry], from directory: [String], to folder: SelectedFolder) {
        direction = .export
        self.directory = directory
        self.folder = folder
        self.entries = entries
        sources = [:]
    }
}
