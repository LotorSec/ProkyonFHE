#pragma once

#include <QByteArray>
#include <QByteArrayView>
#include <QString>

namespace Storage {
enum class State { Missing, Ready, Invalid };
enum class Cipher { Invalid, Aes256Gcm, XChaCha20Poly1305 };
struct Location {
    QString root;
    QString mountId;
    quint64 inode = 0;
    quint64 device = 0;
    bool matches(int fd) const;
    QString cipher() const { return root + "/.prokyon-vault"; }
    bool current() const;
};

struct Tools {
    QString engine;
    QString worker;
    QString runtime;
    static Tools local();
};

// Reads the declared content cipher. Unlock still authenticates the wrapped key.
Cipher cipherProfile(const QString &cipherDirectory);
QString cipherName(Cipher cipher);
bool validConfig(const QString &cipher);
bool validPassphrase(QByteArrayView password, bool create);
State inspect(const Location &location);
QString identity(const QString &root);
QString identity(int fd);
bool available(const Tools &tools);
QString fileHelper();
bool initialize(const Tools &tools, const Location &location, QByteArray password,
                Cipher cipher = Cipher::Aes256Gcm);
bool unlock(const Tools &tools, const Location &location, QByteArray password, bool guarded = false, bool *writeIssue = nullptr);
bool lock(const Tools &tools);
bool sample(const Tools &tools);

// Empty means no mount. An unknown result on failure must not be treated as locked.
struct View {
    bool known;
    QString path;
    bool open() const { return known && !path.isEmpty(); }
};
View view(const Tools &tools);
} // namespace Storage
