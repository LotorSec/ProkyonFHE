// Copyright (c) 2026 LotorSec. Licensed under the MIT license.
#include "sharing.h"
#include "backend.h"
#include "secretbuffer.h"
#include "unlocklimit.h"

#include <QCryptographicHash>
#include <QFileInfo>
#include <QScopeGuard>
#include <QStringEncoder>
#include <QUuid>
#include <QtConcurrentRun>

using IndividualFile::Result;

Sharing::Sharing(Backend *backend)
    : m_workspace(backend ? backend->desk() : nullptr), m_runtime(Storage::Tools::local().runtime),
      m_helper(Storage::fileHelper()) {
    connect(&m_picker, &Picker::chosen, this, &Sharing::chosen);
    connect(&m_picker, &Picker::cancelled, this, [this] {
        m_picking = Nothing;
        emit changed();
    });
    connect(&m_picker, &Picker::failed, this, [this] {
        m_picking = Nothing;
        fail(tr("Could not open the chooser. Try again."));
    });
    connect(&m_job, &QFutureWatcher<Result>::finished, this, &Sharing::completed);
}

Sharing::~Sharing() {
    if (m_work) m_work->cancel = true;
    m_job.waitForFinished();
}

QString Sharing::mode() const {
    switch (m_request.action) {
    case Action::Send: return "send";
    case Action::Generate: return "generate";
    case Action::Receive: return "receive";
    default: return {};
    }
}

bool Sharing::ready() const {
    if (m_workspace && m_workspace->m_backend->lockdown()) return false;
    if (busy() || m_done || !available() || m_request.output.isEmpty()) return false;
    if (m_request.action == Action::Generate) return true;
    if (m_request.token.isEmpty()) return false;
    if (m_request.action == Action::Send) return !m_fingerprint.isEmpty();
    return m_request.action == Action::Receive && !m_request.identityToken.isEmpty();
}

void Sharing::clear() {
    m_picking = Nothing;
    m_picker.cancel();
    if (m_work) {
        m_work->cancel = true;
        // The lock path unmounts immediately after this signal. Release the
        // vault descriptors, including the helper's copy, before it proceeds.
        if (m_request.inVault) m_job.waitForFinished();
    }
    m_request = {};
    m_failed = m_done = false;
    m_note.clear();
    m_fingerprint.clear();
    emit changed();
}

void Sharing::dismissReport() {
    m_report.clear();
    emit changed();
}

void Sharing::begin(const QString &mode) {
    if (busy() || (m_workspace && m_workspace->m_backend->lockdown())) return;
    clear();
    if (mode == "send") m_request.action = Action::Send;
    if (mode == "receive") m_request.action = Action::Receive;
    if (mode == "generate") m_request.action = Action::Generate;
    emit changed();
}

void Sharing::fail(const QString &message) {
    m_failed = true;
    m_note = message;
    emit changed();
}

void Sharing::choose(Choice choice, const QString &caption) {
    if (!available() || busy() || m_done || m_request.action == Action::None) return;
    m_failed = false;
    m_note.clear();
    m_picking = choice;
    emit changed();
    m_picker.open(false, choice == Destination, caption);
}

void Sharing::selectFile(QObject *browser, int index, bool receive) {
    if (busy() || !available() || (m_workspace && m_workspace->m_backend->lockdown())) return;
    begin(receive ? "receive" : "send");
    const auto *files = qobject_cast<FileBrowser *>(browser);
    if (!m_workspace || !files || (files != m_workspace->vault() && files != m_workspace->local()
        && files != m_workspace->m_backend->files()))
        return fail(tr("Select a file from Files or the workspace."));
    const bool inside = files->inVault();
    const auto folder = files->fileDirectory();
    const auto row = files->rows().value(index).toMap();
    const auto name = row.value("name").toString();
    const auto path = folder.root + '/' + name;
    QString token;
    if ((files == m_workspace->vault() && !inside) || (files == m_workspace->local() && inside)
        || !files->unchanged(index)
        || row.value("status").toString() != (inside ? "inside" : "outside")
        || name.endsWith(".identity") || name.endsWith(".pqkey") || name.endsWith(".prokyon-key")
        || (receive && !name.endsWith(".share.age"))
        || (inside && (!m_workspace->authorized(folder)
            || !IndividualFile::identifyVault(path, folder.mountId, token)))
        || (!inside && (path.startsWith(m_runtime + '/') || !IndividualFile::identify(path, token))))
        return fail(tr("The selected file is unavailable or changed. Select a regular file again."));
    m_request.source = path;
    m_request.token = token;
    m_request.listedFolder = folder;
    m_request.listedStamp = row.value("stamp").toString();
    m_request.inVault = inside;
    emit changed();
}

void Sharing::chooseSource() {
    if (m_request.action == Action::Generate) return;
    choose(Source, m_request.action == Action::Send ? tr("Choose a local file to share")
                                                   : tr("Choose the encrypted .age package"));
}

void Sharing::chooseKey() {
    if (m_request.action == Action::Generate) return;
    choose(Key, m_request.action == Action::Send ? tr("Choose the recipient’s public key file")
                                                : tr("Choose your encrypted private identity"));
}

void Sharing::chooseDestination() {
    choose(Destination, m_request.action == Action::Generate ? tr("Choose a private folder for your two key files")
                                                            : tr("Choose a private folder for the copy"));
}

void Sharing::chosen(const QString &path) {
    if (m_picking == Nothing) return;
    const auto choice = m_picking;
    m_picking = Nothing;
    const bool send = m_request.action == Action::Send;
    const bool local = !path.isEmpty() && path != m_runtime && !path.startsWith(m_runtime + '/');
    if (choice == Source) {
        m_request.source.clear();
        m_request.token.clear();
        m_request.listedFolder = {};
        m_request.listedStamp.clear();
        m_request.inVault = false;
        if (!local || (!send && !path.endsWith(".age")) || path.endsWith(".identity")
            || path.endsWith(".pqkey") || !IndividualFile::identify(path, m_request.token))
            return fail(send ? tr("Choose a regular local file outside the vault. Key files and links are excluded.")
                             : tr("Choose a local .age file encrypted for your public key."));
        m_request.source = path;
    } else if (choice == Key) {
        m_request.identity.clear();
        m_request.identityToken.clear();
        m_request.recipient.clear();
        m_fingerprint.clear();
        if (send) {
            if (!local || !IndividualFile::readRecipient(path, m_request.recipient))
                return fail(tr("Choose a file containing exactly one public age key, starting with age1."));
            m_fingerprint = QString::fromLatin1(QCryptographicHash::hash(m_request.recipient + '\n',
                                                                        QCryptographicHash::Sha256).toHex());
        } else if (!local || !IndividualFile::identify(path, m_request.identityToken)) {
            return fail(tr("Choose your passphrase-protected identity file."));
        }
        m_request.identity = path;
    } else {
        m_request.output.clear();
        m_request.destination = local ? IndividualFile::shareDestination(path) : Storage::Location{};
        if (!m_request.destination.inode)
            return fail(tr("Choose a writable local folder you own that supports private temporary files."));
        const QString prefix = path + "/Prokyon-";
        if (m_request.action == Action::Generate) {
            m_request.output = prefix + "private.identity";
        } else {
            // Keep source names out of the package. The restored file has an
            // inert suffix until the recipient explicitly renames it.
            m_request.output = prefix + QUuid::createUuid().toString(QUuid::Id128)
                + (send ? ".share.age" : ".received");
        }
    }
    emit changed();
}

bool Sharing::submit(const QString &confirmedFingerprint, const QString &password, const QString &repeat) {
    if (!ready()) return false;
    const auto reject = [this](const QString &message) {
        fail(message);
        return false;
    };
    if (m_helper != Storage::fileHelper() || !m_request.destination.current())
        return reject(tr("The helper or folder changed. Check your installation and choose the folder again."));
    const bool send = m_request.action == Action::Send;
    const bool generate = m_request.action == Action::Generate;
    std::shared_ptr<SecretBuffer> secret;
    qsizetype size = 0;
    if (m_request.inVault && (!m_workspace || !m_workspace->authorized(m_request.listedFolder)))
        return reject(tr("The vault changed or is locked. Select the file again."));
    if (send) {
        if (confirmedFingerprint != m_fingerprint || m_fingerprint.isEmpty())
            return reject(tr("Compare the fingerprint with the recipient before sharing."));
    } else {
        if (generate && password != repeat) return reject(tr("The passphrases do not match."));
        secret = std::make_shared<SecretBuffer>();
        QStringEncoder encode(QStringEncoder::Utf8, QStringConverter::Flag::Stateless);
        if (!secret->data() || password.size() > 255 || !password.isValidUtf16()
            || encode.requiredSpace(password.size()) > SecretBuffer::Capacity)
            return reject(tr("Enter a passphrase on one line, up to 255 UTF-8 bytes."));
        size = encode.appendToBuffer(secret->data(), password) - secret->data();
        if (encode.hasError() || QStringView(password).trimmed().isEmpty()
            || !Storage::validPassphrase(QByteArrayView(secret->data(), size), generate))
            return reject(generate ? tr("Use at least 15 characters, up to 255 UTF-8 bytes.")
                                   : tr("Enter the passphrase for your private identity."));
    }
    if (!send && !generate && !UnlockLimit::reserve(m_runtime, m_request.identityToken)) {
        const auto wait = UnlockLimit::check(m_runtime, m_request.identityToken);
        return reject(wait.available && wait.seconds > 0
            ? tr("Please wait %1 seconds before trying again.").arg(wait.seconds)
            : tr("Unable to check the attempt limit. Try again later."));
    }
    m_work = std::make_shared<Work>();
    m_work->action = m_request.action;
    m_work->identityToken = m_request.identityToken;
    m_work->outputName = QFileInfo(m_request.output).fileName();
    m_failed = false;
    m_note = generate ? tr("Creating keys and checking the encrypted identity…")
        : send ? tr("Encrypting a copy and checking both files…") : tr("Authenticating the entire package…");
    m_job.setFuture(QtConcurrent::run([helper=m_helper, request=m_request, secret, size, work=m_work] {
        const auto wipe = qScopeGuard([&] { if (secret) ::explicit_bzero(secret->data(), SecretBuffer::Capacity); });
        return IndividualFile::processShare(helper, request,
            secret ? QByteArrayView(secret->data(), size) : QByteArrayView{}, &work->cancel, &work->generatedFingerprint);
    }));
    emit changed();
    return true;
}

void Sharing::completed() {
    const auto work = std::move(m_work);
    if (!work) return;
    const auto result = m_job.result();
    if (result == Result::Ok && work->action == Action::Receive)
        UnlockLimit::clear(m_runtime, work->identityToken);
    if (work->cancel) {
        // Publication cannot be interrupted. Keep only the generated name
        // in the notice, never the cleared source or destination paths.
        if (result == Result::Ok) {
            m_report = work->action == Action::Receive
                ? tr("%1 was saved in the chosen folder before cancellation. It stays readable when the vault locks.").arg(work->outputName)
                : work->action == Action::Generate
                ? tr("Keys were saved before cancellation. Back up Prokyon-private.identity and share only Prokyon-public.txt.")
                : tr("The encrypted copy %1 was saved in the chosen folder before cancellation.").arg(work->outputName);
        }
        emit changed();
        return;
    }
    if (result == Result::Ok) {
        m_done = true;
        if (m_request.action == Action::Receive) {
            m_note = tr("Saved a readable copy. It stays readable when you lock the vault. Check the file type with the sender before renaming it.");
        } else if (m_request.action == Action::Generate) {
            m_fingerprint = work->generatedFingerprint;
            m_note = tr("Keys created. Give senders only Prokyon-public.txt. Back up Prokyon-private.identity and its passphrase separately.");
        } else {
            m_note = tr("Encrypted copy ready. Send the .share.age file yourself and tell the recipient its file type. The original stays in place.");
        }
        emit changed();
        return;
    }
    switch (result) {
    case Result::Exists: return fail(tr("A file with this name already exists. Choose another folder. Nothing was replaced."));
    case Result::Changed: return fail(tr("A file or folder changed. Check the destination and select the files again."));
    case Result::Invalid: return fail(m_request.action == Action::Send
        ? tr("The public key is invalid or unsupported. Ask for the original public key file.")
        : tr("Could not authenticate. Check the package, private identity and passphrase."));
    case Result::NoSpace: return fail(tr("Storage is full. Check the destination before retrying."));
    default: return fail(tr("Could not finish verification. Check the destination before retrying. Keep your originals."));
    }
}
