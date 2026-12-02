#pragma once

#include "task/TaskRecord.h"

#include <QObject>
#include <QProcess>
#include <QString>
#include <QStringList>

class QTimer;

class UUUAdapter : public QObject {
    Q_OBJECT
public:
    explicit UUUAdapter(QObject* parent = nullptr);

    void setExecutable(const QString& path);
    QString executable() const;
    bool executableFound() const;
    void setTimeoutSeconds(int seconds);

    void listDevices();
    void listPartitions(const QString& scriptPath, const QString& usb);
    void start(const DeviceInfo& device, const FlashRequest& request);
    // 定制脚本烧录：走 Flash 模式（阶段解析 + 超时 + 证据判定），命令为
    // `[-ms <序列号>|-m <USB>] -b <脚本> <参数...>`；device 非空时只烧这一台。
    void startScript(const QString& scriptPath, const QStringList& arguments,
                     const DeviceInfo& device = DeviceInfo());
    void runUtility(const QStringList& args, const QString& workingDir);
    void cancel();
    bool isRunning() const;

    // 失败原因分析：把最后执行的命令映射成中文原因与建议，供界面直接展示。
    QString failureDetail(FlashError error) const;

    // 最后一条 `Start Cmd:` 命令（失败时定位到具体步骤，并识别 saveenv 这类可选步骤）。
    QString lastCommand() const { return m_lastCommand; }

signals:
    void devicesReady(QVector<DeviceInfo> devices, QString error);
    void partitionsReady(QVector<FatPartition> partitions, QString error);
    void output(QString line);
    void stageChanged(TaskStage stage, int percent);
    void finished(int exitCode, bool success, FlashError error);
    void utilityFinished(int exitCode, bool success, QString message);
    // 读回校验等 utility 的逐段进度：uuu 的 crc / write 会打印 `N%`。
    void utilityProgress(int percent);

private:
    enum class Mode { Idle, List, ListParts, Flash, Utility };

    QString resolveExecutable() const;
    // 设备过滤：优先 `-ms <序列号>`（重新枚举后 USB 路径会变，序列号不变），
    // 序列号不可用（空 / 占位 12345678）时退回 `-m <USB 路径>`。
    static QStringList deviceFilterArgs(const DeviceInfo& device);
    void drain();
    void handleLine(const QString& line);
    void setStage(TaskStage stage, int percent);
    void onStageTimeout();
    void onFinished(int exitCode, QProcess::ExitStatus status);
    void onError(QProcess::ProcessError error);
    FlashError classifyFailure() const;

    QString m_override;
    QProcess* m_proc = nullptr;
    QTimer* m_stageTimer = nullptr;
    Mode m_mode = Mode::Idle;
    QString m_buffer;
    QString m_listText;
    int m_timeoutSeconds = 30;
    bool m_cancel = false;
    bool m_timedOut = false;
    bool m_successEvidence = false;
    bool m_failureEvidence = false;
    bool m_permissionEvidence = false;
    bool m_verifyEvidence = false;
    QString m_utilityError;
    QString m_utilityLast;
    QString m_lastCommand;  // Flash 模式里最后一条 `Start Cmd:` 的命令（失败时定位到具体步骤）
    TaskStage m_stage = TaskStage::WaitDevice;
    TaskStage m_failureStage = TaskStage::WaitDevice;
    int m_runId = 0;
};
