#include "backupspace.h"

#include <QtTest>

#include <limits>

class BackupSpaceTests : public QObject {
    Q_OBJECT

private slots:
    void estimate_data() {
        QTest::addColumn<quint64>("bytes");
        QTest::addColumn<bool>("ninefold");
        QTest::addColumn<quint64>("expected");
        constexpr quint64 max = std::numeric_limits<quint64>::max();
        constexpr quint64 reserve = 64ULL * 1024 * 1024;
        constexpr quint64 limit = max - reserve;
        constexpr quint64 nine = limit / 5 * 2;

        QTest::newRow("plain empty") << quint64(0) << false << reserve;
        QTest::newRow("ninefold empty") << quint64(0) << true << reserve;
        QTest::newRow("plain one") << quint64(1) << false << reserve + 1;
        QTest::newRow("ninefold one rounds down") << quint64(1) << true << reserve + 2;
        QTest::newRow("ninefold two") << quint64(2) << true << reserve + 5;
        QTest::newRow("plain limit") << limit << false << max;
        QTest::newRow("plain over limit") << limit + 1 << false << quint64(0);
        QTest::newRow("plain max") << max << false << quint64(0);
        QTest::newRow("ninefold limit") << nine << true << reserve + 2 * nine + nine / 2;
        QTest::newRow("ninefold over limit") << nine + 1 << true << quint64(0);
        QTest::newRow("ninefold max") << max << true << quint64(0);
    }

    void estimate() {
        QFETCH(quint64, bytes);
        QFETCH(bool, ninefold);
        QFETCH(quint64, expected);
        QCOMPARE(BackupSpace::estimate(bytes, ninefold), expected);
    }
};

QTEST_APPLESS_MAIN(BackupSpaceTests)
#include "backupspace_tests.moc"
