import Darwin
import Foundation

/// A location hint only. The helper still validates the vault and its credentials.
enum VaultFinder {
    struct Results: Sendable {
        let folders: [URL]
        let incomplete: Bool
    }

    private static func openDirectory(_ url: URL) -> Int32 {
        url.withUnsafeFileSystemRepresentation { path in
            guard let path else { return -1 }
            return Darwin.open(path, O_RDONLY | O_DIRECTORY | O_NOFOLLOW_ANY | O_CLOEXEC)
        }
    }

    private static func allowedRoot(_ url: URL) -> Bool {
        url.isFileURL && (url.host ?? "").isEmpty && url.path.hasPrefix("/") &&
        !url.pathComponents.contains { $0 == ".." || $0.lowercased() == ".prokyon-vault" }
    }

    private static func visible(_ url: URL, _ info: stat) -> Bool {
        guard !url.lastPathComponent.hasPrefix("."), info.st_flags & UInt32(UF_HIDDEN) == 0,
              let values = try? url.resourceValues(forKeys: [.isHiddenKey, .isPackageKey])
        else { return false }
        return values.isHidden == false && values.isPackage == false
    }

    private static func markers(in url: URL, parent: Int32, info: stat) -> Bool {
        var backing = stat()
        let name = ".prokyon-vault"
        guard info.st_uid == geteuid(), info.st_mode & 0o022 == 0,
              fstatat(parent, name, &backing, AT_SYMLINK_NOFOLLOW) == 0,
              backing.st_mode & S_IFMT == S_IFDIR, backing.st_dev == info.st_dev,
              backing.st_uid == geteuid(), backing.st_mode & 0o022 == 0 else { return false }
        let fd = openDirectory(url.appendingPathComponent(name, isDirectory: true))
        guard fd >= 0 else { return false }
        defer { close(fd) }
        var opened = stat()
        guard fstat(fd, &opened) == 0, opened.st_dev == backing.st_dev,
              opened.st_ino == backing.st_ino else { return false }
        for file in ["gocryptfs.conf", "gocryptfs.diriv"] {
            var entry = stat()
            guard fstatat(fd, file, &entry, AT_SYMLINK_NOFOLLOW) == 0,
                  entry.st_mode & S_IFMT == S_IFREG, entry.st_dev == info.st_dev,
                  entry.st_nlink == 1,
                  file == "gocryptfs.conf" ? (1...65536).contains(entry.st_size) : entry.st_size == 16
            else { return false }
        }
        return true
    }

    static func isCandidate(_ url: URL) -> Bool {
        guard allowedRoot(url) else { return false }
        let fd = openDirectory(url)
        guard fd >= 0 else { return false }
        defer { close(fd) }
        var info = stat(), iv = stat()
        return fstat(fd, &info) == 0 && visible(url, info) &&
            (try? url.resourceValues(forKeys: [.volumeIsLocalKey]).volumeIsLocal) == true &&
            fstatat(fd, "gocryptfs.diriv", &iv, AT_SYMLINK_NOFOLLOW) != 0 && errno == ENOENT &&
            markers(in: url, parent: fd, info: info)
    }

    /// Search shallow folders first. Keep no open handles in the queue and verify
    /// every child against its parent's no-follow stat before reading the directory.
    static func find(under root: URL) throws -> Results {
        try Task.checkCancellation()
        guard allowedRoot(root) else { throw CocoaError(.fileReadNoPermission) }
        var queue: [(url: URL, depth: Int, expected: stat?)] = [(root, 0, nil)]
        var next = 0, remaining = 65_536
        var folders: [URL] = []
        var incomplete = false
        while next < queue.count {
            try Task.checkCancellation()
            let (url, depth, expected) = queue[next]
            next += 1
            let fd = openDirectory(url)
            guard fd >= 0, let directory = fdopendir(fd) else {
                if fd >= 0 { close(fd) }
                if depth == 0 { throw CocoaError(.fileReadNoPermission) }
                incomplete = true
                continue
            }
            defer { closedir(directory) }
            var info = stat()
            guard fstat(fd, &info) == 0,
                  expected.map({ $0.st_dev == info.st_dev && $0.st_ino == info.st_ino }) ?? true
            else { incomplete = true; continue }
            if depth == 0, try url.resourceValues(forKeys: [.volumeIsLocalKey]).volumeIsLocal != true {
                throw CocoaError(.fileReadUnsupportedScheme)
            }
            guard visible(url, info) else { continue }
            var iv = stat()
            guard fstatat(fd, "gocryptfs.diriv", &iv, AT_SYMLINK_NOFOLLOW) != 0, errno == ENOENT else { continue }
            if markers(in: url, parent: fd, info: info) {
                folders.append(url)
                if folders.count >= 128 { incomplete = true; break }
            }
            while remaining > 0 {
                try Task.checkCancellation()
                errno = 0
                guard let item = readdir(directory) else {
                    if errno != 0 { incomplete = true }
                    break
                }
                remaining -= 1
                let kind = item.pointee.d_type
                guard kind == UInt8(DT_DIR) || kind == UInt8(DT_UNKNOWN) else { continue }
                let length = Int(item.pointee.d_namlen)
                let name = withUnsafeBytes(of: item.pointee.d_name) {
                    String(bytes: $0.prefix(length), encoding: .utf8)
                }
                guard let name, !name.hasPrefix(".") else { continue }
                var child = stat()
                guard fstatat(fd, name, &child, AT_SYMLINK_NOFOLLOW) == 0 else { incomplete = true; continue }
                guard child.st_mode & S_IFMT == S_IFDIR, child.st_dev == info.st_dev,
                      child.st_flags & UInt32(UF_HIDDEN) == 0 else { continue }
                guard depth < 12, queue.count < 4096 else { incomplete = true; continue }
                queue.append((url.appendingPathComponent(name, isDirectory: true), depth + 1, child))
            }
            // Still test all previously queued folders themselves after the entry limit.
            if remaining == 0 { incomplete = true }
        }
        return Results(folders: folders, incomplete: incomplete)
    }
}
