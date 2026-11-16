#pragma once

#include "config/AppConfig.h"
#include "task/TaskRecord.h"
#include "uuu/UUUAdapter.h"

#include <QFile>
#include <QObject>
#include <optional>

class TaskManager : public QObject {
    Q_OBJECT
public:
    explicit TaskManager(QObject* parent = nullptr);

    void detect(bool silent = false);
    QString submit(const FlashRequest& request);
    void verifyCrc(const FlashRequest& request);
    void resetDevice();
    void listFatPartitions(const QString& media);
    void writeFatFile(const QString& filePath, const QString& media,
                      const QString& devicePartition, const QString& targetName);
    void cancel(const QString& taskId);
    void setBootChecked(const QString& taskId, bool checked);
    void setExecutable(const QString& path);
    void beginQuit();

    AppConfig& config();

    QVector<TaskRecord> history() const;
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
    bool isQuitting() const;

signals:
    void devicesChanged(QVector<DeviceInfo> devices);
    void taskChanged(TaskRecord task);
    void logLine(QString taskId, QString text);
    void activityChanged();
    void utilityFinished(QString title, bool ok, QString message);
    void partitionsChanged(QVector<FatPartition> partitions);

private:
    void applyConfig();
    void load();
    void persist();
    void replaceHistory(const TaskRecord& task);
    void onDevices(QVector<DeviceInfo> devices, QString error);
    void onPartitions(QVector<FatPartition> partitions, QString error);
    void onOutput(const QString& line);
    void onStage(TaskStage stage, int percent);
    void onFinished(int exitCode, bool success, FlashError error);
    void onUtilityFinished(int exitCode, bool success, QString message);

    AppConfig m_config;
    UUUAdapter m_uuu;
    QVector<TaskRecord> m_history;
    QVector<DeviceInfo> m_devices;
    QVector<FatPartition> m_partitions;
    std::optional<TaskRecord> m_current;
    QFile m_log;
    QString m_detectError;
    FlashError m_detectErrorCode = FlashError::None;
    QString m_lastOutput;
    QString m_partitionsError;
    bool m_utility = false;
    bool m_listingParts = false;
    QString m_utilityTitle;
    bool m_detecting = false;
    bool m_cancelRequested = false;
    bool m_quitting = false;
};
