#include "api/FlashApiServer.h"
#include "task/TaskManager.h"
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QTemporaryDir>
#include <QtTest>
#include <cstdio>

namespace {
QByteArray fixture(const QString& file)
{
    QFile f(QDir(qEnvironmentVariable("UVS_CONFIG_DIR")).filePath(file));
    return f.open(QIODevice::ReadOnly) ? f.readAll() : QByteArray {};
}
bool save(const QString& name, const QByteArray& data)
{
    QFile f(QDir(qEnvironmentVariable("UVS_CONFIG_DIR")).filePath(name));
    return f.open(QIODevice::WriteOnly) && f.write(data) == data.size();
}
const QByteArray header = "Path Chip Pro Vid Pid BcdVersion Serial_no\n";
const QByteArray boards = "1:1 MX95 SDPS: 0x1fc9 0x015d 0x0001 SAME\n"
                          "1:2 MX95 SDPS: 0x1fc9 0x015d 0x0001 SAME\n";
}

class OperationScopeTest : public QObject {
    Q_OBJECT
private slots:
    void singleBoardAndCancel()
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        qputenv("UVS_CONFIG_DIR", dir.path().toLocal8Bit());
        TaskManager tasks;
        tasks.setExecutable(QCoreApplication::applicationFilePath());
        QVERIFY(save("flash.lst", "uuu_version 1.5.243\nFB: done\n"));
        const QString script = dir.filePath("flash.lst");
        tasks.flashSelectedScript(script, {}, "1:2");
        QVERIFY(tasks.running().isEmpty());
        QVERIFY(save("devices", header + boards));
        tasks.detect();
        QTRY_COMPARE(tasks.devices().size(), 2);
        tasks.config().setBoardId(tasks.config().chipConfig("MX95").boards.value(0).id);
        tasks.flashSelectedScript(script, {}, "1:2");
        QCOMPARE(tasks.running().size(), 1);
        QCOMPARE(tasks.running().first().device.usbPath, QString("1:2"));
        QTRY_VERIFY(fixture("args").contains("-m 1:2"));
        tasks.cancelAll();
        QTRY_VERIFY(tasks.running().isEmpty());

        // Finishing a job immediately starts a fresh device enumeration.
        QTRY_VERIFY(!tasks.isDetecting());
        QTest::qWait(250);
        FlashRequest request;
        request.bootloaderPath = script;
        request.linuxImagePath = script;
        QStringList ids;
        QTRY_VERIFY_WITH_TIMEOUT(([&] {
            if (ids.isEmpty())
                ids = tasks.submit(request);
            return !ids.isEmpty();
        }()),
            3000);
        QCOMPARE(ids.size(), 2);
        FlashApiServer api(&tasks);
        QVERIFY(api.listen(0));
        QNetworkAccessManager net;
        auto cancel = [&](QByteArray body) {
            QNetworkRequest req(QUrl(QString("http://127.0.0.1:%1/v1/cancel").arg(api.port())));
            req.setHeader(QNetworkRequest::ContentTypeHeader, "application/json");
            auto* reply = net.post(req, body);
            QSignalSpy finished(reply, &QNetworkReply::finished);
            if (!reply->isFinished() && !finished.wait(3000))
                return -1;
            const int code = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
            reply->deleteLater();
            return code;
        };
        for (const auto body :
            { "", "{", "{}", "{\"taskId\":\"\"}", "{\"all\":\"true\"}", "{\"all\":true,\"taskId\":\"x\"}" })
            QCOMPARE(cancel(body), 400);
        QCOMPARE(cancel("{\"taskId\":\"unknown\"}"), 404);
        QCOMPARE(tasks.running().size(), 2);
        QCOMPARE(cancel("{\"taskId\":\"" + ids.first().toUtf8() + "\"}"), 200);
        QTRY_COMPARE(tasks.running().size(), 1);
        QCOMPARE(tasks.running().first().id, ids.last());
        QCOMPARE(cancel("{\"all\":true}"), 200);
        QTRY_VERIFY(tasks.running().isEmpty());
    }

    void fatRequiresLiveTable()
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        qputenv("UVS_CONFIG_DIR", dir.path().toLocal8Bit());
        TaskManager tasks;
        tasks.setExecutable(QCoreApplication::applicationFilePath());
        QVERIFY(save("devices", header + "1:1 FB: 0x1fc9 0x0152 0x0001 ABC\n"));
        QVERIFY(save("file", "data"));
        tasks.detect();
        QTRY_COMPARE(tasks.devices().size(), 1);
        tasks.listFatPartitions("sd");
        QTRY_VERIFY(tasks.hasBoardTable("sd"));
        QVERIFY(!tasks.hasBoardTable("emmc"));
        tasks.writeFatFile(dir.filePath("file"), "sd", "1:9", "file");
        QVERIFY(!tasks.isUtilityRunning());
        tasks.writeFatFile(dir.filePath("file"), "sd", "1:1", "file");
        QTRY_VERIFY(fixture("args").contains("fat_write"));
        QVERIFY(fixture("args").contains("-m 1:1"));
        QTRY_VERIFY(!tasks.isUtilityRunning());
        QVERIFY(save("fail", "1"));
        tasks.listFatPartitions("sd");
        QTRY_VERIFY(!tasks.isListingPartitions());
        QVERIFY(!tasks.hasBoardTable("sd"));
        tasks.writeFatFile(dir.filePath("file"), "sd", "1:1", "file");
        QVERIFY(!tasks.isUtilityRunning());
    }
};

int main(int argc, char** argv)
{
    QCoreApplication app(argc, argv);
    const auto args = app.arguments().mid(1);
    if (args.contains("-lsusb")) {
        std::fputs(fixture("devices").constData(), stdout);
        return 0;
    }
    if (args.contains("-b")) {
        save("args", args.join(' ').toUtf8());
        if (args.last().endsWith("list_parts.lst")) {
            std::puts("Partition Map for MMC device 1 -- Partition Type: DOS\nPart Start Sector UUID Type\n1 "
                      "16384 262144 12345678-01 0c Boot");
            return fixture("fail").isEmpty() ? 0 : 1;
        }
        if (args.contains("fat_write"))
            return 0;
        QThread::sleep(20);
        return 0;
    }
    OperationScopeTest test;
    return QTest::qExec(&test, argc, argv);
}
#include "OperationScopeTest.moc"
