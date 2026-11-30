#include "task/ReleaseStore.h"
#include <QTemporaryDir>
#include <QtTest>

class ReleaseStoreTest : public QObject {
    Q_OBJECT
private slots:
    void publishDownloadAndVerifyOffline()
    {
        QTemporaryDir temp;
        QDir base(temp.path());
        QVERIFY(base.mkpath("recipe/images"));
        auto write = [&](const QString& path, const QByteArray& bytes) {
            QFile f(base.filePath(path));
            return f.open(QIODevice::WriteOnly) && f.write(bytes) == bytes.size();
        };
        QVERIFY(write("recipe/flash.lst", "uuu_version 1.5.165\nSDP: boot -f images/boot.bin"));
        QVERIFY(write("recipe/images/boot.bin", "sample image"));
        const QString src = base.filePath("recipe"), hub = base.filePath("hub"), cache = base.filePath("cache");
        const QJsonObject meta { { "id", "test-1" }, { "entry", "flash.lst" }, { "board", "test" },
            { "media", "sd" } };
        using namespace ReleaseStore;
        QVERIFY(write("recipe/flash.lst", "SDP: boot -f missing.bin"));
        QVERIFY(!transfer(src, hub, meta, true, false).isEmpty());
        QVERIFY(write("recipe/flash.lst", "SDP: boot -f C:/images/boot.bin"));
        QVERIFY(!transfer(src, hub, meta, true, false).isEmpty());
        QVERIFY(write("recipe/flash.lst", "uuu_version 1.5.165\nSDP: boot -f images/boot.bin"));
        QVERIFY(transfer(src, hub, meta, true, false).isEmpty());
        QVERIFY(!transfer(src, hub, meta, true, false).isEmpty());
        const QDir release(hub + "/test-1");
        const auto saved = readManifest(release);
        QCOMPARE(saved.value("files").toObject().size(), 2);
        QVERIFY(transfer(release.path(), cache, saved, false, false).isEmpty());
        QVERIFY(write("hub/test-1/images/boot.bin", "bad"));
        QVERIFY(!transfer(release.path(), base.filePath("station2"), saved, false, false).isEmpty());
        QVERIFY(!base.exists("station2/test-1"));
        QVERIFY(base.rename("hub", "offline"));
        const QDir local(cache + "/test-1");
        QVERIFY(transfer(local.path(), cache, readManifest(local), false, true).isEmpty());
        QVERIFY(write("cache/test-1/images/boot.bin", "bad local copy"));
        QVERIFY(!transfer(local.path(), cache, readManifest(local), false, true).isEmpty());
    }
};
QTEST_APPLESS_MAIN(ReleaseStoreTest)
#include "ReleaseStoreTest.moc"
