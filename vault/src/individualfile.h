#pragma once

#include "storage.h"

#include <QByteArrayView>
#include <QString>
#include <atomic>
#include <memory>

namespace IndividualFile {
enum class Result { Ok, Exists, Invalid, Failed, Changed, Cancelled, NoSpace, TouchUnavailable, TouchPolicy };

struct Receipt {
    QString path, output;
private:
    // Copies share a single use. Paths alone never authorize a removal.
    struct Proof;
    std::shared_ptr<Proof> proof;
    friend Result process(const QString &, const QString &, bool, QByteArrayView,
                          const std::atomic_bool *, Receipt &, const QString &);
    friend Result processVault(const QString &, const QString &, const QString &, const QString &,
                               bool, QByteArrayView, const std::atomic_bool *, Receipt &, const QString &,
                               const Storage::Location &);
    friend bool verifiedVaultCopy(const Receipt &);
    friend Result removeVerified(const Receipt &, QString *);
};

bool identify(const QString &source, QString &token);

// Recipient shares are independent copies. They never mint a removal receipt.
enum class ShareAction { None, Send, Receive, Generate };
struct ShareRequest {
    ShareAction action = ShareAction::None;
    QString source, token, identity, identityToken;
    Storage::Location destination, listedFolder;
    QString listedStamp;
    bool inVault = false;
    QByteArray recipient;
    QString output;
    QString publicPath() const { return destination.root + "/Prokyon-public.txt"; }
};
Storage::Location shareDestination(const QString &path);
bool readRecipient(const QString &path, QByteArray &recipient);
Result processShare(const QString &helper, const ShareRequest &request, QByteArrayView password,
                    const std::atomic_bool *cancel, QString *publicFingerprint = nullptr);

// Immutable, standalone portable copies. Credentials are never embedded in the
// archive. An owner credential may additionally require a security key.
struct PortableFile {
    QString source, token, keyPath, keyToken;
    Storage::Location keyFolder;
    bool seal = false, requireTouch = false, verifiedPair = false;
    // The caller pins the authenticated vault folder for a seal or a vault
    // source. Opening a vault archive also requires a chosen local folder.
    Storage::Location vaultFolder;
    bool sourceInVault = false;
    Storage::Location restoreFolder;
    // Set vaultFolder first. A generated document has a virtual source name
    // and an immutable memory file shared by all copies of this request.
    bool setDocument(const QString &name, const QString &type, const QString &text);
    bool document() const { return bool(m_document); }
    qint64 sourceSize() const;
    QString output() const;
    QString recoveryPath() const;
    bool ready() const;
private:
    struct Document;
    std::shared_ptr<const Document> m_document;
    friend struct PortableSource;
};
bool portableAvailable();

// One control per job. The caller requests a pause and the worker acknowledges
// it at a safe point. Progress measures work in millionths, not file bytes.
// Phases: 1 key setup, 2 seal, 3 owner check, 4 recovery check, 5 restore,
// 6 independent file hashes, 7 publication (cannot pause).
struct StreamControl {
    std::atomic_bool pause{false}, paused{false};
    std::atomic_int phase{0}, touch{0};
    std::atomic<quint64> done{0}, total{0};
};
// Native age accepts at most 4096 header bytes. Each 64 KiB payload block
// adds a 16-byte tag. Allow room for a nonce and a final partial block.
constexpr qint64 snapshotLimit = 64 * 1024 * 1024;
constexpr qint64 maxPrivateAgeSize = snapshotLimit + 4096 + 16 + (snapshotLimit / 65536 + 1) * 16;
// Parse the helper transcript independently of how often the GUI polls.
struct TouchSequence {
    bool seal, required, pair;
    int step = 0;
    bool accept(QByteArrayView line);
    bool complete() const { return !required || step == (pair ? 11 : 3); }
};
// A private read produces only a sealed anonymous descriptor.
struct Snapshot {
    Snapshot() = default;
    Snapshot(const Snapshot &) = delete;
    Snapshot &operator=(const Snapshot &) = delete;
    ~Snapshot();
    int fd = -1;
    qint64 size = 0;
};
bool canReadPrivate(const PortableFile &request);
Result readPrivate(const QString &helper, const PortableFile &request, QByteArrayView password,
                   bool recoveryOnly, const std::atomic_bool *cancel, StreamControl *control,
                   Snapshot &snapshot);

Result processPortable(const PortableFile &request, QByteArrayView password,
                       QByteArrayView recovery, const std::atomic_bool *cancel,
                       StreamControl *control = nullptr, QString *publishedStamp = nullptr);
// Worker only. A successful operation publishes a new sibling, preserving the input.
Result process(const QString &helper, const QString &source, bool seal, QByteArrayView password,
               const std::atomic_bool *cancel, Receipt &receipt, const QString &expectedToken = {});
// Check the chosen local folder before requesting any passphrase or
// reserving an unlock attempt. No named output is created here.
bool exportReady(const QString &output, const Storage::Location &destination);
// The caller supplies the mount ID of its authenticated, open gocryptfs view.
bool identifyVault(const QString &source, const QString &vaultMountId, QString &token);
// Seal a reviewed local or vault file directly into that view. Open a reviewed
// vault .age file only into a new, explicitly chosen local output.
Result processVault(const QString &helper, const QString &source, const QString &output,
                    const QString &vaultMountId, bool seal, QByteArrayView password,
                    const std::atomic_bool *cancel, Receipt &receipt, const QString &expectedToken,
                    const Storage::Location &expectedDestination = {});
// Worker only. Recheck both files before closing the view, without removing either.
bool verifiedVaultCopy(const Receipt &receipt);
// Only after explicit confirmation of a successful seal. If rollback cannot
// restore the original name, recoveryPath identifies the temporary sibling.
Result removeVerified(const Receipt &receipt, QString *recoveryPath = nullptr);
} // namespace IndividualFile
