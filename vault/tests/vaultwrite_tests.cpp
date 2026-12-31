#include "vaultwrite.h"

#include <QDir>
#include <QFile>
#include <QScopeGuard>
#include <QTemporaryDir>
#include <QXmlStreamReader>
#include <QtTest>

#include <zip.h>
#include <future>
#include <sys/stat.h>

namespace {
using VaultWrite::create;
using VaultWrite::Result;

Storage::Location location(const QString &path) {
    struct stat dir{};
    if (::stat(QFile::encodeName(path), &dir)) return {};
    return {path, Storage::identity(path), dir.st_ino, dir.st_dev};
}
QByteArray readFile(const QString &path) {
    QFile file(path);
    return file.open(QIODevice::ReadOnly) ? file.readAll() : QByteArray();
}
QStringList entries(const QString &path) {
    return QDir(path).entryList(QDir::AllEntries | QDir::Hidden | QDir::NoDotAndDotDot);
}
} // namespace

class VaultWriteTests final : public QObject {
    Q_OBJECT
private slots:
    void nestedFolderAndUtf8() {
        QTemporaryDir root;
        const auto outer = location(root.path());
        QCOMPARE(create(outer, "Field notes", "folder"), Result::Ok);
        const auto nested = location(root.filePath("Field notes"));
        struct stat st{};
        QCOMPARE(::stat(QFile::encodeName(nested.root), &st), 0);
        QCOMPARE(st.st_mode & 0777, 0700);
        const QString name = "Crème 🔑.md";
        const QString note = "# Test\n\n雪 — 🙂\n\n";
        QCOMPARE(create(nested, name, "md", note), Result::Ok);
        const auto path = nested.root + '/' + name;
        QCOMPARE(readFile(path), note.toUtf8());
        QCOMPARE(::stat(QFile::encodeName(path), &st), 0);
        QCOMPARE(st.st_mode & 0777, 0600);
        QCOMPARE(create(nested, "empty.txt", "txt"), Result::Ok);
        QCOMPARE(QFileInfo(nested.root + "/empty.txt").size(), 0);
        QCOMPARE(entries(nested.root).size(), 2);
        QCOMPARE(entries(root.path()), QStringList{"Field notes"});
    }

    void noReplacement() {
        QTemporaryDir root;
        const auto dir = location(root.path());
        QCOMPARE(create(dir, "report.txt", "txt", "first"), Result::Ok);
        QCOMPARE(create(dir, "report.txt", "txt", "second"), Result::Exists);
        QCOMPARE(create(dir, "report.txt", "folder"), Result::Exists);
        QCOMPARE(create(dir, "folder.md", "folder"), Result::Ok);
        QCOMPARE(create(dir, "folder.md", "md", "test"), Result::Exists);
        QCOMPARE(create(dir, "folder.md", "folder"), Result::Exists);
        QVERIFY(QFile::link(root.filePath("report.txt"), root.filePath("alias.txt")));
        QCOMPARE(create(dir, "alias.txt", "txt", "third"), Result::Exists);
        QVERIFY(QFileInfo(root.filePath("alias.txt")).isSymLink());
        QCOMPARE(readFile(root.filePath("report.txt")), QByteArray("first"));
        QCOMPARE(entries(root.path()).size(), 3); // No leftover stages.
    }

    void oneUnmodifiedWinner() {
        QTemporaryDir root;
        const auto dir = location(root.path());
        const auto put = [&](QChar letter) {
            return create(dir, "note.txt", "txt", QString(100000, letter));
        };
        auto first = std::async(std::launch::async, put, 'A');
        const auto b = put('B');
        const auto a = first.get();
        QVERIFY((a == Result::Ok && b == Result::Exists) || (a == Result::Exists && b == Result::Ok));
        QCOMPARE(readFile(root.filePath("note.txt")), QByteArray(100000, a == Result::Ok ? 'A' : 'B'));
        QCOMPARE(entries(root.path()), QStringList{"note.txt"});
    }

    void validateNamesAndTypes() {
        QTemporaryDir root;
        const auto dir = location(root.path());
        const QStringList invalid{"", ".", "..", ".prokyon-vault", ".hidden", "/file", "a/b", "a\\b",
                                  " hi", "a ", "a\nb", "a\tb", "a\u202eb", "a\u2028b", "a\u200bb",
                                  QString(1, QChar::Null), QString(1, QChar(0xd800)), QString(128, QChar(0xe9)),
                                  "gocryptfs.conf", "gocryptfs.diriv", "Prokyon Recovery", "old.prokyon-key"};
        for (const auto &name : invalid) {
            QVERIFY(!VaultWrite::validName(name));
            QCOMPARE(create(dir, name, "folder"), Result::Invalid);
        }
        QVERIFY(VaultWrite::validName(QString(255, 'a')));
        QCOMPARE(create(dir, "image.jpg", "jpg"), Result::Invalid);
        QCOMPARE(create(dir, "draft.txt", "md"), Result::Invalid);
        QCOMPARE(create(dir, "draft.md", "md", QString(1, QChar::Null)), Result::Invalid);
        QCOMPARE(create(dir, "draft.txt", "txt", QString(1, QChar(0xd800))), Result::Invalid);
        QCOMPARE(create(dir, "folder", "folder", "discarded?"), Result::Invalid);
        QCOMPARE(create(dir, "draft.odt", "odt", "discarded?"), Result::Invalid);
        QVERIFY(entries(root.path()).isEmpty());
    }

    void sizeBoundInBytes() {
        QTemporaryDir root;
        const auto dir = location(root.path());
        const auto limit = VaultWrite::MaxTextBytes;
        const QString note(limit / 2, QChar(0xe9));
        QCOMPARE(create(dir, "limit.txt", "txt", note), Result::Ok);
        QCOMPARE(readFile(root.filePath("limit.txt")), note.toUtf8());
        QCOMPARE(create(dir, "big.txt", "txt", note + "x"), Result::Invalid);
        QCOMPARE(create(dir, "huge.md", "md", QString(limit + 1, 'a')), Result::Invalid);
        QCOMPARE(entries(root.path()), QStringList{"limit.txt"});
    }

    void rejectStaleLocations() {
        QTemporaryDir root;
        QDir d(root.path());
        QVERIFY(d.mkdir("one"));
        const auto dir = location(d.filePath("one"));
        auto changed = dir;
        changed.mountId.clear();
        QCOMPARE(create(changed, "file.txt", "txt"), Result::Invalid);
        changed = dir;
        changed.inode = 0;
        QCOMPARE(create(changed, "file.txt", "txt"), Result::Invalid);
        changed = dir;
        changed.device = 0;
        QCOMPARE(create(changed, "file.txt", "txt"), Result::Invalid);
        changed = dir;
        changed.mountId += '0';
        QCOMPARE(create(changed, "file.txt", "txt"), Result::Changed);
        QVERIFY(d.rename("one", "old"));
        QVERIFY(d.mkdir("one"));
        QCOMPARE(create(dir, "item", "folder"), Result::Changed);
        QCOMPARE(create(dir, "test.odt", "odt"), Result::Changed);
        QVERIFY(QFile::link(d.filePath("old"), d.filePath("alias")));
        changed = dir;
        changed.root = d.filePath("alias");
        QCOMPARE(create(changed, "test.txt", "txt"), Result::Changed);
        QVERIFY(entries(d.filePath("old")).isEmpty());
        QVERIFY(entries(dir.root).isEmpty());
    }

    void officeFiles_data() {
        QTest::addColumn<QString>("type");
        QTest::addColumn<QByteArray>("kind");
        QTest::addColumn<QString>("element");
        QTest::newRow("document") << QString("odt") << QByteArray("text") << QString("text:p");
        QTest::newRow("spreadsheet") << QString("ods") << QByteArray("spreadsheet") << QString("table:table-cell");
    }
    void officeFiles() {
        QFETCH(QString, type);
        QFETCH(QByteArray, kind);
        QFETCH(QString, element);
        QTemporaryDir root;
        const auto name = "Blank." + type;
        QCOMPARE(create(location(root.path()), name, type), Result::Ok);
        const auto bytes = readFile(root.filePath(name));
        const auto mime = "application/vnd.oasis.opendocument." + kind;
        QCOMPARE(bytes.mid(30, 8), QByteArray("mimetype"));
        QCOMPARE(bytes.mid(38, mime.size()), mime);
        // Stored ZIP data descriptors are rejected by LibreOffice.
        QVERIFY(!(bytes.at(6) & 8));
        auto *zip = zip_open(QFile::encodeName(root.filePath(name)), ZIP_RDONLY | ZIP_CHECKCONS, nullptr);
        QVERIFY(zip);
        const auto cleanup = qScopeGuard([&] { zip_discard(zip); });
        QCOMPARE(zip_get_num_entries(zip, 0), 3);
        QMap<QByteArray, QByteArray> items;
        for (auto key : {"mimetype", "content.xml", "META-INF/manifest.xml"}) {
            zip_stat_t info{};
            QCOMPARE(zip_stat(zip, key, 0, &info), 0);
            QVERIFY(info.size > 0 && info.size <= 8192);
            auto *file = zip_fopen(zip, key, 0);
            QVERIFY(file);
            QByteArray data(qsizetype(info.size), Qt::Uninitialized);
            const auto n = zip_fread(file, data.data(), info.size);
            QCOMPARE(zip_fclose(file), 0);
            QCOMPARE(n, data.size());
            items[key] = data;
        }
        QCOMPARE(items.value("mimetype"), mime);
        for (auto key : {"content.xml", "META-INF/manifest.xml"}) {
            QXmlStreamReader xml(items.value(key));
            QStringList tags;
            while (!xml.atEnd()) {
                xml.readNext();
                if (xml.isStartElement()) tags << xml.qualifiedName().toString();
            }
            QVERIFY2(!xml.hasError(), qPrintable(xml.errorString()));
            if (QByteArrayView(key) == "content.xml") {
                QCOMPARE(tags.first(), QStringLiteral("office:document-content"));
                QVERIFY(tags.contains(element));
                QVERIFY(tags.contains("office:" + QString::fromLatin1(kind)));
            } else {
                QCOMPARE(tags.first(), QStringLiteral("manifest:manifest"));
                QCOMPARE(tags.count("manifest:file-entry"), 2);
                QVERIFY(items.value(key).contains(mime));
                QVERIFY(items.value(key).contains("content.xml"));
            }
        }
    }
};
QTEST_GUILESS_MAIN(VaultWriteTests)
#include "vaultwrite_tests.moc"
