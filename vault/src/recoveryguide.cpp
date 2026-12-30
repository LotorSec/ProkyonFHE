#include "recoveryguide.h"

#include <QAbstractTextDocumentLayout>
#include <QBuffer>
#include <QFile>
#include <QGuiApplication>
#include <QLocale>
#include <QPainter>
#include <QPdfWriter>
#include <QTextDocument>
#include <QtConcurrentRun>

RecoveryGuide::RecoveryGuide(QObject *parent) : QObject(parent) {
    connect(&m_picker, &Picker::chosen, this, [this](const QString &folder) {
        m_write.setFuture(QtConcurrent::run(&RecoveryGuide::save, folder, m_pdf));
    });
    connect(&m_picker, &Picker::cancelled, this, [this] { setBusy(false); });
    connect(&m_picker, &Picker::failed, this, [this] {
        setBusy(false);
        emit failed();
    });
    connect(&m_write, &QFutureWatcher<QString>::finished, this, [this] {
        const QString name = m_write.result();
        setBusy(false);
        if (name.isEmpty()) emit failed();
        else emit saved(name);
    });
}

RecoveryGuide::~RecoveryGuide() {
    m_write.waitForFinished();
}

void RecoveryGuide::setBusy(bool busy) {
    if (m_busy == busy) return;
    m_busy = busy;
    emit busyChanged();
}

void RecoveryGuide::exportPdf(const QString &caption, const QString &title, const QString &intro,
                              const QVariantList &sections, const QString &footer) {
    if (m_busy) return;
    m_pdf = render(title, intro, sections, footer, QGuiApplication::layoutDirection() == Qt::RightToLeft);
    if (m_pdf.isEmpty()) {
        emit failed();
        return;
    }
    setBusy(true);
    m_picker.open(false, true, caption);
}

// Cancels a pending folder choice. A write already in progress finishes.
void RecoveryGuide::cancel() {
    m_picker.cancel();
}

QByteArray RecoveryGuide::render(const QString &title, const QString &intro, const QVariantList &sections,
                                 const QString &footer, bool rtl) {
    QString html = "<h2>" + title.toHtmlEscaped() + "</h2><p>" + intro.toHtmlEscaped() + "</p>";
    for (const QVariant &entry : sections) {
        const QVariantMap section = entry.toMap();
        html += "<h4>" + section.value("heading").toString().toHtmlEscaped() + "</h4><ol>";
        for (const QString &step : section.value("steps").toStringList())
            html += "<li>" + step.toHtmlEscaped() + "</li>";
        html += "</ol>";
    }
    html += "<p>" + footer.toHtmlEscaped() + "</p>"; // No <small>: it drops below the minimum size.

    QByteArray bytes;
    QBuffer buffer(&bytes);
    if (!buffer.open(QIODevice::WriteOnly)) return {};
    {
        QPdfWriter writer(&buffer);
        writer.setTitle(title);
        writer.setResolution(72); // One device unit is one point.
        writer.setPageSize(QPageSize(QLocale().measurementSystem() == QLocale::ImperialUSSystem
                                         ? QPageSize::Letter : QPageSize::A4));
        QTextDocument document;
        document.documentLayout()->setPaintDevice(&writer);
        document.setDocumentMargin(0);
        QTextOption option = document.defaultTextOption();
        option.setTextDirection(rtl ? Qt::RightToLeft : Qt::LeftToRight);
        option.setWrapMode(QTextOption::WrapAtWordBoundaryOrAnywhere);
        document.setDefaultTextOption(option);

        QSizeF page;
        const auto layOut = [&](qreal points, bool compact) {
            writer.setPageMargins(compact ? QMarginsF(12, 10, 12, 10) : QMarginsF(16, 14, 16, 14),
                                  QPageLayout::Millimeter);
            page = QSizeF(writer.width(), writer.height());
            QFont font("sans-serif");
            font.setPointSizeF(points);
            document.setDefaultFont(font);
            document.setIndentWidth(compact ? 20 : 40);
            document.setDefaultStyleSheet(compact ? "h2, h4, p, ol, li { margin-top: 2px; margin-bottom: 2px; }"
                                                  : "");
            document.setHtml(html);
            document.setPageSize(page);
            return document.pageCount() == 1;
        };
        // Prefer one sheet: reflow first, then shrink, but never below 8.5 pt.
        // A guide that still does not fit flows onto more pages at full size.
        if (!layOut(10, false) && !layOut(10, true) && !layOut(9.25, true) && !layOut(8.5, true))
            layOut(10, false);

        QPainter painter;
        if (!painter.begin(&writer)) return {};
        QAbstractTextDocumentLayout::PaintContext context;
        context.palette.setColor(QPalette::Text, Qt::black);
        for (int index = 0; index < document.pageCount(); ++index) {
            if (index && !writer.newPage()) return {};
            context.clip = QRectF(QPointF(0, index * page.height()), page);
            painter.save();
            painter.translate(0, -context.clip.top());
            painter.setClipRect(context.clip);
            document.documentLayout()->draw(&painter, context);
            painter.restore();
        }
        if (!painter.end()) return {};
    }
    return bytes;
}

QString RecoveryGuide::save(const QString &folder, const QByteArray &pdf) {
    if (folder.isEmpty() || pdf.isEmpty()) return {};
    for (int copy = 1; copy <= 100; ++copy) {
        const QString name = copy == 1 ? QStringLiteral("Prokyon recovery guide.pdf")
                                       : QStringLiteral("Prokyon recovery guide %1.pdf").arg(copy);
        QFile file(folder + '/' + name);
        if (!file.open(QIODevice::WriteOnly | QIODevice::NewOnly)) {
            if (file.exists()) continue;
            return {};
        }
        if (file.write(pdf) == pdf.size() && file.flush()) return name;
        file.remove();
        return {};
    }
    return {};
}
