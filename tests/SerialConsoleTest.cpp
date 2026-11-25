#include "serial/SerialConsole.h"

#include <QtTest>

class SerialConsoleTest : public QObject {
    Q_OBJECT

private slots:
    void asciiHasNoIncompleteTail();
    void splitTwoByteSequenceKeepsTail();
    void splitThreeByteSequenceKeepsTail();
    void completeThreeByteSequenceHasNoTail();
    void splitFourByteSequenceKeepsTail();
    void labelFallsBackToPortName();
    void labelJoinsPortNameAndDescription();
    void detectsDebugUartDescriptions();
    void knowsStandardBaudRates();
    void availablePortsReturnsValidEntries();
    void detectsBoardStates();
    void detectsBootMedium();
};

void SerialConsoleTest::asciiHasNoIncompleteTail()
{
    QCOMPARE(SerialConsole::incompleteUtf8Tail(QByteArray()), 0);
    QCOMPARE(SerialConsole::incompleteUtf8Tail(QByteArray("hello")), 0);
    QCOMPARE(SerialConsole::incompleteUtf8Tail(QByteArray("\r\n")), 0);
}

void SerialConsoleTest::splitTwoByteSequenceKeepsTail()
{
    // é = C3 A9：只到 C3 时尾部 1 字节不完整。
    QCOMPARE(SerialConsole::incompleteUtf8Tail(QByteArray::fromHex("C3")), 1);
    QCOMPARE(SerialConsole::incompleteUtf8Tail(QByteArray::fromHex("C3A9")), 0);
}

void SerialConsoleTest::splitThreeByteSequenceKeepsTail()
{
    // 中 = E4 B8 AD。
    QCOMPARE(SerialConsole::incompleteUtf8Tail(QByteArray::fromHex("E4")), 1);
    QCOMPARE(SerialConsole::incompleteUtf8Tail(QByteArray::fromHex("E4B8")), 2);
    // 前面还有 ASCII 时，尾部仍只算序列本身的字节。
    QCOMPARE(SerialConsole::incompleteUtf8Tail(QByteArray::fromHex("41E4B8")), 2);
}

void SerialConsoleTest::completeThreeByteSequenceHasNoTail()
{
    QCOMPARE(SerialConsole::incompleteUtf8Tail(QByteArray::fromHex("E4B8AD")), 0);
}

void SerialConsoleTest::splitFourByteSequenceKeepsTail()
{
    QCOMPARE(SerialConsole::incompleteUtf8Tail(QByteArray::fromHex("F09F")), 2);
    QCOMPARE(SerialConsole::incompleteUtf8Tail(QByteArray::fromHex("F09F9880")), 0);
}

void SerialConsoleTest::labelFallsBackToPortName()
{
    SerialConsole::SerialPortEntry entry;
    entry.portName = QStringLiteral("COM7");
    QCOMPARE(entry.label(), QStringLiteral("COM7"));
}

void SerialConsoleTest::labelJoinsPortNameAndDescription()
{
    SerialConsole::SerialPortEntry entry;
    entry.portName = QStringLiteral("COM7");
    entry.description = QStringLiteral("USB-SERIAL CH340");
    QCOMPARE(entry.label(), QStringLiteral("COM7 — USB-SERIAL CH340"));
}

void SerialConsoleTest::detectsDebugUartDescriptions()
{
    SerialConsole::SerialPortEntry board;
    board.portName = QStringLiteral("COM7");
    board.description = QStringLiteral("USB-SERIAL CH340");
    QVERIFY(board.looksLikeDebugUart());

    // 电脑自带的 Intel AMT 虚拟口不是板子的调试口。
    SerialConsole::SerialPortEntry amt;
    amt.portName = QStringLiteral("COM3");
    amt.description = QStringLiteral("Intel(R) Active Management Technology - SOL");
    QVERIFY(!amt.looksLikeDebugUart());
}

void SerialConsoleTest::knowsStandardBaudRates()
{
    QVERIFY(SerialConsole::isStandardBaud(115200));
    QVERIFY(SerialConsole::isStandardBaud(921600));
    // 15200 是 115200 漏敲一位，不是标准波特率。
    QVERIFY(!SerialConsole::isStandardBaud(15200));
    QVERIFY(!SerialConsole::isStandardBaud(0));
}

void SerialConsoleTest::availablePortsReturnsValidEntries()
{
    const QVector<SerialConsole::SerialPortEntry> ports = SerialConsole::availablePorts();
    for (const SerialConsole::SerialPortEntry& entry : ports)
        QVERIFY(!entry.portName.isEmpty());
}

// 串口输出识别板子跑到哪一步：U-Boot → Linux 启动中 → 已进 Linux。
void SerialConsoleTest::detectsBoardStates()
{
    QCOMPARE(SerialConsole::detectBoardState(QStringLiteral("U-Boot 2024.04 (Jan 01 2024)")),
             SerialConsole::BoardState::Uboot);
    QCOMPARE(SerialConsole::detectBoardState(QStringLiteral("=> mmc list")),
             SerialConsole::BoardState::Uboot);
    QCOMPARE(SerialConsole::detectBoardState(QStringLiteral("[    0.00] Starting kernel ...")),
             SerialConsole::BoardState::LinuxBooting);
    QCOMPARE(SerialConsole::detectBoardState(QStringLiteral("Booting Linux on physical CPU 0x0")),
             SerialConsole::BoardState::LinuxBooting);
    QCOMPARE(SerialConsole::detectBoardState(QStringLiteral("imx8mpevk login:")),
             SerialConsole::BoardState::LinuxReady);
    QCOMPARE(SerialConsole::detectBoardState(QStringLiteral("Welcome to NXP i.MX Release Distro")),
             SerialConsole::BoardState::LinuxReady);
    QCOMPARE(SerialConsole::detectBoardState(QStringLiteral("root@imx8mpevk:~#")),
             SerialConsole::BoardState::LinuxReady);
    // 登录提示与 U-Boot 行同段出现时按 Linux 算（Linux 提示优先）。
    QCOMPARE(SerialConsole::detectBoardState(QStringLiteral("U-Boot 2024.04\nlogin:")),
             SerialConsole::BoardState::LinuxReady);
    QCOMPARE(SerialConsole::detectBoardState(QStringLiteral("random noise")),
             SerialConsole::BoardState::Unknown);
}

// 串口输出识别启动介质：SD / eMMC。
void SerialConsoleTest::detectsBootMedium()
{
    QCOMPARE(SerialConsole::detectBootMedium(QStringLiteral("mmc1: SDHCI ... SD card")),
             SerialConsole::BootMedium::Sd);
    QCOMPARE(SerialConsole::detectBootMedium(QStringLiteral("FSL_SDHC: 1 (SD)")),
             SerialConsole::BootMedium::Sd);
    QCOMPARE(SerialConsole::detectBootMedium(QStringLiteral("mmcblk1p2")),
             SerialConsole::BootMedium::Sd);
    QCOMPARE(SerialConsole::detectBootMedium(QStringLiteral("FSL_SDHC: 0 (eMMC)")),
             SerialConsole::BootMedium::Emmc);
    QCOMPARE(SerialConsole::detectBootMedium(QStringLiteral("mmcblk0p1")),
             SerialConsole::BootMedium::Emmc);
    QCOMPARE(SerialConsole::detectBootMedium(QStringLiteral("nothing here")),
             SerialConsole::BootMedium::Unknown);
}

QTEST_MAIN(SerialConsoleTest)
#include "SerialConsoleTest.moc"
