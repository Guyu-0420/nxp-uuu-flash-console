#pragma once

#include "config/AppConfig.h"
#include "task/TaskRecord.h"
#include "uuu/UUUAdapter.h"

#include <QFile>
#include <QHash>
#include <QObject>

class TaskManager : public QObject {
    Q_OBJECT
public:
    explicit TaskManager(QObject* parent = nullptr);
    ~TaskManager() override;

    void detect(bool silent = false);
    QStringList submit(const FlashRequest& request);
    QString submitError() const;
    void verifyCrc(const FlashRequest& request);
    // 「进入 Bootloader」：uuu -b spl <启动文件>，只把 Bootloader 送进内存并进 Fastboot，不写存储。
    void enterBootloader(const FlashRequest& request);
    void resetDevice();
    void showScript(const QString& name);
    void listFatPartitions(const QString& media);
    // 直接用调试串口里板子 mmc part 打出的分区表覆盖分区列表（uuu 不回传板端文本）。
    void setBoardPartitions(const QVector<FatPartition>& partitions, const QString& media);
    void writeFatFile(const QString& filePath, const QString& media,
                      const QString& devicePartition, const QString& targetName);
    // 定制脚本烧录：uuu -t <秒> -b <脚本路径> <参数...>。
    // media = 目标介质（sd/emmc…），空 = 未知；用于判断要不要做 eMMC 专属修复。
    void flashScript(const QString& scriptPath, const QStringList& arguments,
                     const QString& media = QString());
    // 手动发一条 U-Boot 命令：uuu -t <秒> FB: ucmd <命令>。设备须停在 Fastboot。
    QString flashSelectedScript(const QString& script, const QString& media, const QString& usb, const QString& version = {});
    void sendManualCommand(const QString& command);
    bool cancel(const QString& taskId);
    void cancelAll();
    // 停止正在跑的 utility（读回校验 / 手动命令 / 重启）：uuu 卡在 Fastboot 等待时只能强制结束。
    void cancelUtility();
    bool isFlashTarget(const DeviceInfo& device) const;
    // 脚本烧录可选设备：串行下载的已配置芯片，或已进入 Fastboot 的 NXP 板子
    // （脚本可从 Fastboot 继续）。uuu 自身的 gadget 等其它条目不算。
    bool isScriptTarget(const DeviceInfo& device) const;
    void setBootChecked(const QString& taskId, bool checked);
    void setExecutable(const QString& path);
    void beginQuit();

    AppConfig& config();

    QVector<TaskRecord> history() const;
    QVector<TaskRecord> running() const;
    QVector<TaskRecord> lastBatch() const;
    void reloadHistory();
    QString storageDir() const;
    QString logDirectory() const;
    QVector<DeviceInfo> devices() const;
    QString detectError() const;
    FlashError detectErrorCode() const;
    bool isDetecting() const;
    bool isFlashing() const;
    bool isUtilityRunning() const;
    QString utilityTitle() const;
    QVector<FatPartition> partitions() const;
    QVector<FatPartition> fatPartitions() const;
    QString partitionsError() const;
    bool isListingPartitions() const;
    bool hasBoardTable(const QString& media) const;
    bool hasFatTable(const QString& media) const;
    bool isQuitting() const;

signals:
    void devicesChanged(QVector<DeviceInfo> devices);
    void taskChanged(TaskRecord task);
    void logLine(QString taskId, QString text);
    void activityChanged();
    void utilityFinished(QString title, bool ok, QString message);
    void utilityProgress(int percent);
    void partitionsChanged(QVector<FatPartition> partitions);

private:
    void applyConfig();
    void load();
    void persist();
    void replaceHistory(const TaskRecord& task);
    void onDevices(QVector<DeviceInfo> devices, QString error);
    void onPartitions(QVector<FatPartition> partitions, QString error);
    void onUtilityFinished(int exitCode, bool success, QString message);
    QString startJob(const DeviceInfo& device, const FlashRequest& request);
    // 脚本烧录的单台任务（带 -m）；device.usbPath 为空时退回不加 -m 的单进程。
    QString startScriptJob(const DeviceInfo& device, const QString& scriptPath,
                           const QStringList& arguments, const QString& media,
                           const QString& version = {}, bool pinUsbPort = false);
    void onJobOutput(const QString& id, const QString& line);
    void onJobStage(const QString& id, TaskStage stage, int percent);
    void onJobFinished(const QString& id, int exitCode, bool success, FlashError error);
    // 收尾：写状态、落盘、清理、发信号。
    void finishJob(const QString& id, bool success, FlashError error);
    FlashError classifyDetect(const QVector<DeviceInfo>& devices, const QString& error) const;

    struct Job {
        TaskRecord task;
        UUUAdapter* uuu = nullptr;
        QFile* log = nullptr;
        QString lastOutput;
        bool cancelRequested = false;
        QString scriptText;                 // 定制脚本全文
        QString media;                      // 目标介质（sd/emmc…）；空 = 未知
    };

    AppConfig m_config;
    UUUAdapter m_uuu;
    QHash<QString, Job*> m_jobs;
    QVector<TaskRecord> m_lastBatch;
    QVector<TaskRecord> m_history;
    QVector<DeviceInfo> m_devices;
    QVector<FatPartition> m_partitions;
    QString m_submitError;
    QString m_detectError;
    FlashError m_detectErrorCode = FlashError::None;
    QString m_partitionsError;
    QString m_partitionUsb;
    QString m_partitionSerial;
    QString m_partitionMedia;
    bool m_boardTable = false;
    bool m_utility = false;
    bool m_listingParts = false;
    QString m_utilityTitle;
    bool m_detecting = false;
    bool m_quitting = false;
};
