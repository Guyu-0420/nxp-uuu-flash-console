#pragma once

#include <QObject>
#include <QMap>
#include <QString>
#include <QStringList>
#include <QVector>

// 板型，对应 <chip>-config.cfg 的 [board]。
struct BoardProfile {
    QString id;
    QString name;
    QString bootloader;
    QString debugUart;    // 调试串口（b*.debugUart），如「J1401（DEBUG UART，四路：第3路=A55 核）」
    QString loginSerial;  // 登录串口（b*.loginSerial），如 COM7；本机枚举到的 Linux 登录口
    int loginSerialIndex = 0;  // 登录串口的相对位置（b*.loginSerialIndex）：同一桥接芯片里第 N 路，换电脑也能选对
    QString switchDownload;  // 串行下载拨码（b*.switchDownload），烧录前拨到这档
    QString switchSd;        // SD 启动拨码（b*.switchSd），看启动日志拨到这档
    QString switchEmmc;      // eMMC 启动拨码（b*.switchEmmc）
    QString mmcSd;           // SD 对应的 uuu mmc 设备号（b*.mmcSd），如 "1"；空 = 未知
    QString mmcEmmc;         // eMMC 对应的 uuu mmc 设备号（b*.mmcEmmc）
    QString dtb;          // 本板默认设备树（b*.dtb），如「imx8mp-frdm.dtb」
    QStringList media;    // 可烧录介质（b*.media）= uuu 能写入的介质；空 = 用芯片级 media
    QStringList onboard;  // 板载存储（b*.onboard）= 硬件存在性，可能与 media 不同
                          // （如 MX8MQ 板载 QSPI，但 Boot ROM 不支持从 QSPI 直接启动，
                          //  故 onboard 含 qspi 而 media 不含）
};

// 每芯片配置，对应 <chip>-config.cfg。
struct ChipConfig {
    QString name;
    QString dirName;   // cfg 文件名去掉 -config.cfg（如 imx95），用于 assets/flash/<dir>/
    QString protocol;
    QString script;                       // 默认介质的 uuu 脚本（兼容旧用法，= scripts[mediaDefault]）
    QStringList media;                    // 本芯片可选的介质：sd/emmc/nand/qspi/spi_nand/nvme
    QString mediaDefault;                 // 默认介质
    QMap<QString, QString> scripts;       // 介质 → uuu 内置脚本（sd→sd_all 等）
    QString bootloaderFilter;
    QString linuxFilter;
    QString defaultBoardId;
    QVector<BoardProfile> boards;
    QString downloadPage;
    QString guidePage;
    bool valid = false;

    // 去重后的内置脚本名（取 [script] 的值，保持稳定顺序），供界面「脚本」下拉使用。
    QStringList scriptNames() const
    {
        QStringList out;
        for (auto it = scripts.constBegin(); it != scripts.constEnd(); ++it) {
            if (!out.contains(it.value()))
                out << it.value();
        }
        return out;
    }

    // 某板型可选的介质：板型自己列了就用它，否则回落到芯片级 media。
    // 只保留该芯片 [script] 里真有的介质。
    QStringList mediaForBoard(const QString& boardId) const
    {
        QStringList source = media;
        for (const BoardProfile& board : boards) {
            if (board.id == boardId && !board.media.isEmpty()) {
                source = board.media;
                break;
            }
        }
        QStringList out;
        for (const QString& m : source) {
            if (scripts.contains(m) && !out.contains(m))
                out << m;
        }
        return out.isEmpty() ? media : out;
    }
};

// 程序与配置存放目录：exe 同目录，不可写时回落到用户数据目录。
QString appStorageDir();

// 全局 config.ini 与每芯片 <chip>-config.cfg 的读写。
class AppConfig : public QObject {
    Q_OBJECT
public:
    explicit AppConfig(QObject* parent = nullptr);

    void load();

    QString configDir() const;

    QString uuuPath() const;
    void setUuuPath(const QString& path);

    QString lastDir() const;
    void setLastDir(const QString& dir);

    QString bootloaderPath() const;
    void setBootloaderPath(const QString& path);

    QString linuxImagePath() const;
    void setLinuxImagePath(const QString& path);

    QString boardId() const;
    void setBoardId(const QString& id);

    QString mediaId() const;
    void setMediaId(const QString& id);

    // 串口：记住上次用的端口与波特率，下次打开时带出来。
    QString serialPort() const;
    void setSerialPort(const QString& port);
    int serialBaud() const;
    void setSerialBaud(int baud);

    QString logDir() const;
    QString dataDir() const;

    // 预设参数记忆：按「预设 id」保存上次填的值（文件路径、固定值、下拉选择），
    // 下次选同一预设时自动带出，省得每次重选 loader / wic。
    QMap<QString, QString> presetValues(const QString& presetId) const;
    void setPresetValues(const QString& presetId, const QMap<QString, QString>& values);
    void setDataDir(const QString& dir);
    int timeoutSeconds() const;

    bool resetAfterFlash() const;
    bool verifyAfterFlash() const;
    void setVerifyAfterFlash(bool on);
    QString language() const;

    bool apiEnabled() const;
    int apiPort() const;

    bool chipConfigValid() const;
    bool hasChip(const QString& chip) const;
    QString configError() const;

    ChipConfig chipConfig(const QString& chip) const;
    ChipConfig defaultChipConfig() const;
    // 全部芯片配置（按 cfg 文件名排序），串口页的板型下拉要跨芯片列出全部板型。
    QVector<ChipConfig> chips() const;

private:
    void loadGlobal();
    void saveGlobal();
    void loadChips();
    void writeDefaultChip();
    QString chipConfigDir() const;

    QString m_dir;
    QString m_uuuPath;
    QString m_lastDir;
    QString m_bootloaderPath;
    QString m_linuxImagePath;
    QString m_boardId;
    QString m_mediaId = QStringLiteral("sd");
    QString m_serialPort;
    int m_serialBaud = 115200;
    QString m_logDir = QStringLiteral("logs");
    QString m_dataDir;
    QString m_presetValuesJson;  // 预设参数记忆（JSON：预设 id → {参数名: 值}）
    int m_timeoutSeconds = 30;
    bool m_resetAfterFlash = true;
    bool m_verifyAfterFlash = true;
    bool m_apiEnabled = true;
    int m_apiPort = 8765;
    QString m_language = QStringLiteral("zh_CN");
    QVector<ChipConfig> m_chips;
    bool m_chipConfigValid = false;
    QString m_configError;
};
