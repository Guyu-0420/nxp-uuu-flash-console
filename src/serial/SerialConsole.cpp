#include "serial/SerialConsole.h"

#include <QSerialPort>
#include <QSerialPortInfo>

SerialConsole::SerialConsole(QObject* parent)
    : QObject(parent)
    , m_port(new QSerialPort(this))
{
    connect(m_port, &QSerialPort::readyRead, this, &SerialConsole::onReadyRead);
    connect(m_port, &QSerialPort::errorOccurred, this, &SerialConsole::onErrorOccurred);
}

SerialConsole::~SerialConsole() = default;

QVector<SerialConsole::SerialPortEntry> SerialConsole::availablePorts()
{
    QVector<SerialPortEntry> out;
    const auto ports = QSerialPortInfo::availablePorts();
    for (const QSerialPortInfo& info : ports) {
        SerialPortEntry entry;
        entry.portName = info.portName();
        entry.description = info.description().trimmed();
        entry.vendorId = info.vendorIdentifier();
        entry.productId = info.productIdentifier();
        if (!entry.portName.isEmpty())
            out.push_back(entry);
    }
    return out;
}

int SerialConsole::incompleteUtf8Tail(const QByteArray& data)
{
    for (int k = 1; k <= 3 && k <= data.size(); ++k) {
        const unsigned char c = static_cast<unsigned char>(data.at(data.size() - k));
        if ((c & 0xC0) == 0x80)
            continue;                       // 续字节，继续往前找起始字节
        int len = 0;
        if ((c & 0x80) == 0x00)
            len = 1;
        else if ((c & 0xE0) == 0xC0)
            len = 2;
        else if ((c & 0xF0) == 0xE0)
            len = 3;
        else if ((c & 0xF8) == 0xF0)
            len = 4;
        else
            return 0;                       // 非法起始字节，交给解码器处理
        return len > k ? k : 0;              // 序列没到齐，尾部 k 字节留着
    }
    return 0;
}

bool SerialConsole::isStandardBaud(int baudRate)
{
    static const int rates[] = {9600, 19200, 38400, 57600, 115200,
                              230400, 460800, 921600, 1500000, 3000000};
    for (int rate : rates) {
        if (rate == baudRate)
            return true;
    }
    return false;
}

SerialConsole::BoardState SerialConsole::detectBoardState(const QString& text)
{
    const QString lower = text.toLower();
    // 先看 Linux：出现登录提示 / shell 说明已经起来。
    if (lower.contains(QStringLiteral("login:"))
        || lower.contains(QStringLiteral("welcome to "))
        || lower.contains(QStringLiteral("root@")))
        return BoardState::LinuxReady;
    if (lower.contains(QStringLiteral("starting kernel"))
        || lower.contains(QStringLiteral("booting linux"))
        || lower.contains(QStringLiteral("linux version")))
        return BoardState::LinuxBooting;
    if (lower.contains(QStringLiteral("u-boot 20"))
        || lower.contains(QStringLiteral("=> ")))
        return BoardState::Uboot;
    return BoardState::Unknown;
}

SerialConsole::BootMedium SerialConsole::detectBootMedium(const QString& text)
{
    const QString lower = text.toLower();
    if (lower.contains(QStringLiteral("sd card")) || lower.contains(QStringLiteral("(sd)"))
        || lower.contains(QStringLiteral("mmcblk1")))
        return BootMedium::Sd;
    if (lower.contains(QStringLiteral("emmc")) || lower.contains(QStringLiteral("mmcblk0")))
        return BootMedium::Emmc;
    return BootMedium::Unknown;
}

bool SerialConsole::SerialPortEntry::looksLikeDebugUart() const
{
    static const char* const markers[] = {
        "CH34", "CH91", "CP210", "FTDI", "Silicon Labs", "Prolific",
        "USB Serial", "USB-SERIAL", "USB-Enhanced-SERIAL",
    };
    for (const char* marker : markers) {
        if (description.contains(QLatin1String(marker), Qt::CaseInsensitive))
            return true;
    }
    return false;
}

bool SerialConsole::isOpen() const { return m_port && m_port->isOpen(); }
QString SerialConsole::portName() const { return m_portName; }
QString SerialConsole::errorString() const { return m_error; }

void SerialConsole::open(const QString& portName, int baudRate)
{
    close();
    m_error.clear();
    m_pending.clear();
    m_portName = portName;
    m_baudRate = baudRate;
    m_port->setPortName(portName);
    if (!m_port->open(QIODevice::ReadWrite)) {
        m_error = m_port->errorString();
        emit failed(QStringLiteral("打开 %1 失败：%2").arg(portName, m_error));
        return;
    }
    m_port->setBaudRate(baudRate);
    m_port->setDataBits(QSerialPort::Data8);
    m_port->setParity(QSerialPort::NoParity);
    m_port->setStopBits(QSerialPort::OneStop);
    m_port->setFlowControl(QSerialPort::NoFlowControl);
    m_port->clear();
    emit opened(portName, baudRate);
}

void SerialConsole::close()
{
    if (!m_port || !m_port->isOpen())
        return;
    m_port->close();
    m_pending.clear();
    emit closed();
}

void SerialConsole::send(const QString& text, const QString& lineEnding)
{
    if (!isOpen())
        return;
    QByteArray data = text.toUtf8();
    if (lineEnding == QStringLiteral("CR"))
        data += '\r';
    else if (lineEnding == QStringLiteral("LF"))
        data += '\n';
    else if (lineEnding == QStringLiteral("CR+LF"))
        data += "\r\n";
    m_port->write(data);
    m_port->flush();
}

void SerialConsole::onReadyRead()
{
    if (!m_port)
        return;
    m_pending += m_port->readAll();
    const int tail = incompleteUtf8Tail(m_pending);
    const QByteArray ready = m_pending.left(m_pending.size() - tail);
    m_pending = tail > 0 ? m_pending.right(tail) : QByteArray();
    if (!ready.isEmpty())
        emit received(QString::fromUtf8(ready));
}

void SerialConsole::onErrorOccurred()
{
    if (!m_port || m_port->error() == QSerialPort::NoError)
        return;
    m_error = m_port->errorString();
    emit failed(m_error);
    if (!m_port->isOpen())
        emit closed();
}
