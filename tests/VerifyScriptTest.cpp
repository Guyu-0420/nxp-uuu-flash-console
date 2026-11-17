#include "task/VerifyScript.h"

#include <QtTest>

class VerifyScriptTest : public QObject
{
    Q_OBJECT

private slots:
    void sdSkipsFirstEightMegabytes();
    void nvmeReadsFromZero();
    void qspiReadsBootloader();
};

void VerifyScriptTest::sdSkipsFirstEightMegabytes()
{
    const QString script = VerifyScript::body(QStringLiteral("emmc"));
    QVERIFY(script.startsWith(QStringLiteral("uuu_version")));
    QVERIFY(script.contains(QStringLiteral("FB: ucmd mmc dev ${emmc_dev}")));
    QVERIFY(script.contains(QStringLiteral("FB: crc -f _image -seek 0x800000 -skip 0x800000")));
}

void VerifyScriptTest::nvmeReadsFromZero()
{
    const QString script = VerifyScript::body(QStringLiteral("nvme"));
    QVERIFY(script.contains(QStringLiteral("FB: ucmd nvme scan")));
    QVERIFY(script.contains(QStringLiteral("-format \"nvme read $loadaddr\" -blksz 512")));
    QVERIFY(!script.contains(QStringLiteral("0x800000")));
}

void VerifyScriptTest::qspiReadsBootloader()
{
    const QString script = VerifyScript::body(QStringLiteral("qspi"));
    QVERIFY(script.contains(QStringLiteral("FB: ucmd sf probe")));
    QVERIFY(script.contains(QStringLiteral("-format \"sf read $loadaddr\" -blksz 1")));
    QVERIFY(!script.contains(QStringLiteral("0x800000")));
}

QTEST_MAIN(VerifyScriptTest)
#include "VerifyScriptTest.moc"
