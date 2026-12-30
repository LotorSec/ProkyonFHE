#include "answerpreview.h"

#include <QClipboard>
#include <QGuiApplication>
#include <QRegularExpression>

namespace {

// Year first, ASCII digits, nothing around it: no day/month order to guess.
QDate parse(const QString &text) {
    static const QRegularExpression shape(QStringLiteral("\\A[0-9]{4}-[0-9]{2}-[0-9]{2}\\z"));
    return shape.match(text).hasMatch() ? QDate::fromString(text, Qt::ISODate) : QDate();
}

}

QString AnswerPreview::answerOn(const QString &date, const QDate &today) {
    const QDate due = parse(date);
    if (!due.isValid() || !today.isValid() || due < today)
        return {};
    return today.daysTo(due) <= 30 ? QStringLiteral("Yes") : QStringLiteral("No");
}

bool AnswerPreview::isPast(const QString &date, const QDate &today) {
    const QDate due = parse(date);
    return due.isValid() && due < today;
}

QString AnswerPreview::answer(const QString &date) const {
    return answerOn(date, QDate::currentDate());
}

bool AnswerPreview::past(const QString &date) const {
    return isPast(date, QDate::currentDate());
}

bool AnswerPreview::copy(const QString &date, const QString &shown) const {
    const QString current = answer(date);
    if (current.isEmpty() || current != shown)
        return false;
    QGuiApplication::clipboard()->setText(current);
    return true;
}
