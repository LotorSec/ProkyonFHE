#pragma once

#include <QDate>
#include <QObject>
#include <QString>

// Answers one fixed question, "Is renewal due within 30 days?", from a date the
// owner types. Local only: nothing is stored, logged or sent, and only copy()
// touches the clipboard.
class AnswerPreview : public QObject {
    Q_OBJECT

public:
    using QObject::QObject;

    // "Yes" from today through 30 calendar days ahead, "No" later than that.
    // Empty, so there is nothing to copy, for anything but a real YYYY-MM-DD
    // date that has not passed.
    static QString answerOn(const QString &date, const QDate &today);
    static bool isPast(const QString &date, const QDate &today);

    Q_INVOKABLE QString answer(const QString &date) const;
    Q_INVOKABLE bool past(const QString &date) const;
    // Copies the answer only while it still equals the one on screen, so a
    // preview left open past midnight is never silently swapped.
    Q_INVOKABLE bool copy(const QString &date, const QString &shown) const;
};
