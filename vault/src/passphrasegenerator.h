#pragma once

#include "secretbuffer.h"

#include <QObject>
#include <QString>
#include <sys/random.h>

// Stateless and local. A new request never derives from a vault, an earlier
// credential or a preference. The caller owns the returned editor text.
class PassphraseGenerator final : public QObject {
    Q_OBJECT
public:
    Q_INVOKABLE QString generate() const {
        static constexpr char alphabet[] = "abcdefghijkmnpqrstuvwxyz23456789";
        static_assert(sizeof(alphabet) - 1 == 32);
        constexpr int count = 28;
        SecretBuffer random;
        if (!random.data() || ::getrandom(random.data(), count, GRND_NONBLOCK) != count)
            return {};

        // Five uniformly distributed bits per byte. Hyphens are literal and
        // contribute no randomness. Omit 0, 1, l and o for transcription.
        QString result;
        result.reserve(count + (count - 1) / 4);
        for (int i = 0; i < count; ++i) {
            if (i && i % 4 == 0) result += u'-';
            result += QLatin1Char(alphabet[static_cast<unsigned char>(random.data()[i]) & 31]);
        }
        return result;
    }

    // Advisory only, for newly chosen text. Avoid making a lowercase copy
    // or sending any part of a passphrase to a lookup service.
    Q_INVOKABLE bool common(const QString &text) const {
        const auto value = QStringView(text).trimmed();
        if (value.isEmpty()) return false;
        for (const QStringView phrase : {u"password", u"password123456789", u"123456789012345",
                u"1234567890123456", u"qwertyuiopasdfghjkl", u"correct horse battery staple",
                u"correcthorsebatterystaple", u"this is a password", u"this is a passphrase",
                u"this is my password", u"prokyon vault password"}) {
            if (value.compare(phrase, Qt::CaseInsensitive) == 0) return true;
        }
        for (int period = 1; period <= 10 && period * 2 <= value.size(); ++period) {
            if (value.size() % period == 0 && value.sliced(period).compare(
                    value.first(value.size() - period), Qt::CaseInsensitive) == 0)
                return true;
        }
        return false;
    }
};
