#pragma once

#include <QByteArray>
#include <QString>
#include <atomic>

// Deterministic hash of encrypted names, types, lengths and payloads. Empty
// means the tree could not be read consistently. A signature pins the result.
// On success, bytes receives a full-copy estimate including per-entry
// overhead. On failure it receives zero. The caller budgets format and reserve.
QByteArray vaultFingerprint(const QString &source, const QString &mountId, quint64 *bytes = nullptr);

enum class CopyResult { Ok, Invalid, Exists, Io, Changed };

// Linux only. The caller must keep this standard gocryptfs vault locked,
// check the selected volumes and exclude concurrent writers for the whole call.
// Both paths must be absolute, without symlinks. Destination must be absent.
// Copies regular-file bytes and directory structure, not permissions, ownership,
// ACLs, xattrs, timestamps, sparse allocation, or hard links. Use filesystems
// supporting these names, openat2, fsync and atomic rename with NOREPLACE.
// Verification checks the encrypted bytes, not the passphrase or vault contents.
// A crash or I/O failure may leave a hidden staging folder. An I/O failure on
// the final parent sync can leave a complete copy whose durability is unknown.
[[nodiscard]] CopyResult copyVault(const QString &source, const QString &destination,
                                   const QString &sourceId = {}, const QString &destinationId = {});

// Copy a selected directory into the live private view as view/<basename>.
// Excludes the vault and recovery directories directly under source. Nested
// vaults, nested recovery directories and recovery key files stop the import.
// No source deletion. Same metadata, exclusive access and sync limits as above.
// The caller pins the source mount/device/inode and view mount at selection. Cancellation
// before publication returns Io and attempts to discard only our own staging.
[[nodiscard]] CopyResult importFolder(const QString &source, const QString &view,
                                      const QString &sourceId, quint64 sourceInode, quint64 sourceDevice,
                                      const QString &viewId, const std::atomic_bool *cancel);
