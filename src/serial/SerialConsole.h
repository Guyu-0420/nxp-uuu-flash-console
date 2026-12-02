#pragma once

#include <QByteArray>
#include <QObject>
#include <QString>
#include <QVector>

class QSerialPort;

// 串口控制台：把板子的 DEBUG UART 接到界面里。
// uuu 只看得见 USB 阶段，SPL 起不来时原因只在串口上；板子没进 Fastboot 时
// uuu 也发不出命令，得从这里进 U-Boot 控制台。
class SerialConsole : public QObject {
    Q_OBJECT
public:
    explicit SerialConsole(QObject* parent = nullptr);
    ~SerialConsole() override;

    // 一个可用串口：portName 是「COM7」，description 是设备管理器里的描述。
    struct SerialPortEntry {
        QString portName;
        QString description;
        quint16 vendorId = 0;   // 桥接芯片的 VID/PID：同一芯片的几路串口用它分组
        quint16 productId = 0;

        // 下拉里显示的名字：有描述就给「COM7 — 描述」，否则只给端口名。
        QString label() const
        {
            return description.isEmpty()
                ? portName
                : portName + QStringLiteral(" — ") + description;
        }

        // 像不像板子的调试口：板子一般用 USB 转串口芯片（CH34x / CH9114 / CP210x / FTDI 等），
        // 电脑自带的虚拟口（如 Intel AMT）不像，最容易选错。
        bool looksLikeDebugUart() const;
    };

    static QVector<SerialPortEntry> availablePorts();

    // 常用波特率：板子的调试口默认 115200。填错不会报错，只会收到乱码。
    static bool isStandardBaud(int baudRate);

    // 板子当前跑到哪一步：从串口输出识别，用于页面展示（串口日志里能看出进没进 Linux）。
    enum class BoardState {
        Unknown,       // 还没有可识别的输出
        Uboot,         // 停在 U-Boot 命令行
        LinuxBooting,  // Linux 内核启动中
        LinuxReady,    // 已进入 Linux（登录界面 / shell）
    };
    static BoardState detectBoardState(const QString& text);

    // 启动介质：从串口输出识别（SD / eMMC）。
    enum class BootMedium {
        Unknown,
        Sd,
        Emmc,
    };
    static BootMedium detectBootMedium(const QString& text);

    // 结尾处不完整 UTF-8 序列的字节数（0 = 可以整段解码）。
    // 串口按块到达，多字节字符可能被切在块边界，直接解码会出替换符。
    static int incompleteUtf8Tail(const QByteArray& data);

    bool isOpen() const;
    QString portName() const;
    QString errorString() const;

public slots:
    void open(const QString& portName, int baudRate);
    void close();
    // lineEnding 取「CR」「LF」「CR+LF」「无」。
    void send(const QString& text, const QString& lineEnding);

signals:
    void opened(const QString& portName, int baudRate);
    void closed();
    void received(const QString& text);
    void failed(const QString& message);

private:
    void onReadyRead();
    void onErrorOccurred();

    QSerialPort* m_port = nullptr;
    QByteArray m_pending;   // 结尾不完整的 UTF-8 序列，等下一块到齐再解码
    QString m_portName;
    int m_baudRate = 115200;
    QString m_error;
};
