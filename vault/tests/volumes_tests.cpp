#include "volumes.h"

#include <QDir>
#include <QSignalSpy>
#include <QTemporaryDir>
#include <QtTest>

namespace {

bool writeFile(const QString &path, const QByteArray &data) {
    QFile file(path);
    return QDir().mkpath(QFileInfo(path).absolutePath()) && file.open(QIODevice::WriteOnly)
        && file.write(data) == data.size();
}

const QByteArray usbEntry = "81 34 8:1 / /run/media/test/Work\\040SSD rw,nosuid shared:119 - exfat /dev/sda1 rw\n";
const QString usbPath = "/run/media/test/Work SSD";

} // namespace

class VolumesTests : public QObject {
    Q_OBJECT

    QTemporaryDir temp;
    QString info = temp.filePath("mountinfo");
    QString sys = temp.filePath("sys");
    QString usb = sys + "/devices/pci0/usb3/3-1/block/sda/sda1";
    QString sata = sys + "/devices/pci0/ata0/block/sdb/sdb1";
    QSet<quint64> hidden;
    Volumes drives{info, sys, [this](const QString &, quint64 id, bool *) {
                       return hidden.contains(id) ? QString() : QString::number(id);
                   }, nullptr};

    void block(const QString &path, const QString &number) {
        QVERIFY(QDir().mkpath(path));
        QVERIFY(QFile::link(path, sys + "/dev/block/" + number));
    }

private slots:
    void initTestCase() {
        QVERIFY(temp.isValid());
        QVERIFY(QDir().mkpath(sys + "/dev/block"));
        block(usb, "8:1");
        QVERIFY(writeFile(usb + "/partition", "1\n"));
        QVERIFY(writeFile(QFileInfo(usb).absolutePath() + "/removable", "0\n"));
        block(sata, "8:17");
        QVERIFY(writeFile(sata + "/partition", "1\n"));
        QVERIFY(writeFile(QFileInfo(sata).absolutePath() + "/removable", "0\n"));
    }

    void init() {
        hidden.clear();
        QVERIFY(writeFile(info, {}));
        drives.refresh();
    }

    void usbSsdAndNestedMount() {
        const auto card = sys + "/devices/platform/mmc_host/mmc1/mmc1:1/block/mmcblk1";
        block(card, "179:0");
        QVERIFY(writeFile(card + "/device/type", "SD\n"));
        QVERIFY(writeFile(info, usbEntry
            + "82 81 179:0 / /run/media/test/Work\\040SSD/Photos rw - vfat /dev/mmcblk1 ro\n"));
        drives.refresh();
        QCOMPARE(drives.drives().size(), 2);
        const QVariantMap expected{{"label", "Work SSD"}, {"path", usbPath}, {"id", "81"},
                                   {"writable", true}, {"filesystem", "exfat"}};
        QCOMPARE(drives.drives().first().toMap(), expected);
        QVERIFY(drives.contains(usbPath + "/Photos"));
        QVERIFY(!drives.drives().last().toMap()["writable"].toBool());
        QVERIFY(!drives.contains(usbPath + "/SomeFolder"));
        QVERIFY(!drives.contains(usbPath + "/"));
    }

    void rejectOtherDevicesAndInvalidPaths() {
        block(sys + "/devices/virtual/block/loop1", "7:1");
        block(sys + "/devices/pci0/nvme/nvme0/nvme0n1", "259:1");
        QVERIFY(writeFile(info,
            "43 34 8:17 / /mnt/storage rw - ext4 /dev/sdb1 rw\n"
            "44 34 259:1 / /mnt/windows rw - ntfs3 /dev/nvme0n1 rw\n"
            "45 34 7:1 / /media/loop rw - ext4 /dev/loop1 rw\n"
            "46 34 8:1 / /media/remote rw - nfs host:/share rw\n"
            "47 34 8:1 / /media/plain rw - fuse.gocryptfs gocryptfs rw\n"
            "48 34 8:1 / /boot rw - vfat /dev/sda1 rw\n"
            "49 34 8:1 / /home rw - ext4 /dev/sda1 rw\n"
            "50 34 8:1 / / rw - ext4 /dev/sda1 rw\n"
            "51 34 8:1 / /mnt/data/../storage rw - exfat /dev/sda1 rw\n"
            "52 34 8:1 / /media/data\\012fake rw - exfat /dev/sda1 rw\n"
            "53 34 8:1 /sub /media/bind rw - ext4 /dev/sda1 rw\n"
            "54 34 8:1 / /media/partial rw - exfat\n"
            "malformed\n"));
        drives.refresh();
        QVERIFY(drives.drives().isEmpty());
    }

    void removableAndMappedUsb() {
        auto removable = sys + "/devices/platform/reader/block/sdc";
        block(removable, "8:32");
        QVERIFY(writeFile(removable + "/removable", "1\n"));
        const auto dm = sys + "/devices/virtual/block/dm-1";
        block(dm, "253:1");
        QVERIFY(writeFile(dm + "/dm/uuid", "CRYPT-LUKS2-test"));
        QVERIFY(QDir().mkpath(dm + "/slaves"));
        QVERIFY(QFile::link(usb, dm + "/slaves/sda1"));
        QVERIFY(writeFile(info,
            "61 34 8:32 / /media/card ro - ext4 /dev/sdc rw\n"
            "62 34 253:1 / /mnt/unlocked rw - ext4 /dev/mapper/test rw\n"));
        drives.refresh();
        QVERIFY(drives.contains("/media/card"));
        QVERIFY(!drives.drives().first().toMap()["writable"].toBool());
        QVERIFY(drives.contains("/mnt/unlocked"));
        QVERIFY(writeFile(dm + "/dm/uuid", "LVM-test"));
        QVERIFY(!drives.contains("/mnt/unlocked"));
        QVERIFY(writeFile(dm + "/dm/uuid", "CRYPT-LUKS2-test"));
        QVERIFY(QFile::link(sata, dm + "/slaves/sdb1"));
        QVERIFY(!drives.contains("/mnt/unlocked"));
    }

    void changesAndRemountAtSamePath() {
        QSignalSpy changes(&drives, &Volumes::changed);
        QVERIFY(writeFile(info, usbEntry));
        QVERIFY(QMetaObject::invokeMethod(&drives, "refresh", Qt::QueuedConnection));
        QTRY_COMPARE(changes.count(), 1);
        QVERIFY(drives.contains(usbPath));
        drives.refresh();
        QCOMPARE(changes.count(), 1);
        const auto other = QByteArray(usbEntry).replace("81 34", "99 34");
        QVERIFY(writeFile(info, other));
        QVERIFY(!drives.contains(usbPath));
        drives.refresh();
        QCOMPARE(changes.count(), 2);
        QCOMPARE(drives.drives().first().toMap()["id"].toString(), "99");
        QVERIFY(writeFile(info, usbEntry + other));
        hidden.insert(81);
        drives.refresh();
        QCOMPARE(drives.drives().size(), 1);
        QCOMPARE(changes.count(), 2);
        QVERIFY(QFile::remove(info));
        QVERIFY(!drives.contains(usbPath));
        drives.refresh();
        QCOMPARE(changes.count(), 3);
        QVERIFY(drives.drives().isEmpty());
    }

    void blockDeviceGoneBeforeUnmount() {
        const auto second = sys + "/devices/pci0/usb7/7-1/block/sdf";
        block(second, "8:80");
        QVERIFY(writeFile(info, "120 34 8:80 / /mnt/USB rw - ntfs3 /dev/sdf rw\n"));
        drives.refresh();
        QVERIFY(drives.contains("/mnt/USB"));
        QVERIFY(QFile::remove(sys + "/dev/block/8:80"));
        QVERIFY(!drives.contains("/mnt/USB"));
        drives.refresh();
        QVERIFY(drives.drives().isEmpty());
    }
};

QTEST_GUILESS_MAIN(VolumesTests)
#include "volumes_tests.moc"
