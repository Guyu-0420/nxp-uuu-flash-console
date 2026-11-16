#include "task/TaskManager.h"

#include "uuu/OutputParser.h"

#include "task/PartitionTable.h"

#include <QCoreApplication>
#include <QDateTime>
#include <QDir>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QSaveFile>

namespace {

QJsonObject toJson(const TaskRecord& task)
{
    QJsonObject obj;
    obj.insert(QStringLiteral("id"), task.id);
    obj.insert(QStringLiteral("startedAt"), task.startedAt.toString(Qt::ISODate));
    obj.insert(QStringLiteral("endedAt"), task.endedAt.toString(Qt::ISODate));
    obj.insert(QStringLiteral("usbPath"), task.device.usbPath);
    obj.insert(QStringLiteral("chip"), task.device.chip);
    obj.insert(QStringLiteral("protocol"), task.device.protocol);
    obj.insert(QStringLiteral("vid"), task.device.vid);
    obj.insert(QStringLiteral("pid"), task.device.pid);
    obj.insert(QStringLiteral("bootloaderPath"), task.bootloaderPath);
    obj.insert(QStringLiteral("linuxImagePath"), task.linuxImagePath);
    obj.insert(QStringLiteral("boardName"), task.boardName);
    obj.insert(QStringLiteral("target"), task.target);
    obj.insert(QStringLiteral("state"), taskStateName(task.state));
    obj.insert(QStringLiteral("stage"), static_cast<int>(task.stage));
    obj.insert(QStringLiteral("percent"), task.percent);
    obj.insert(QStringLiteral("exitCode"), task.exitCode);
    obj.insert(QStringLiteral("errorCode"), flashErrorName(task.errorCode));
    obj.insert(QStringLiteral("message"), task.message);
    obj.insert(QStringLiteral("bootChecked"), task.bootChecked);
    obj.insert(QStringLiteral("logPath"), task.logPath);
    return obj;
}

TaskRecord fromJson(const QJsonObject& obj)
{
    TaskRecord task;
    task.id = obj.value(QStringLiteral("id")).toString();
    task.startedAt = QDateTime::fromString(obj.value(QStringLiteral("startedAt")).toString(), Qt::ISODate);
    task.endedAt = QDateTime::fromString(obj.value(QStringLiteral("endedAt")).toString(), Qt::ISODate);
    task.device.usbPath = obj.value(QStringLiteral("usbPath")).toString();
    task.device.chip = obj.value(QStringLiteral("chip")).toString();
    task.device.protocol = obj.value(QStringLiteral("protocol")).toString();
    task.device.vid = obj.value(QStringLiteral("vid")).toString();
    task.device.pid = obj.value(QStringLiteral("pid")).toString();
    task.bootloaderPath = obj.value(QStringLiteral("bootloaderPath")).toString();
    task.linuxImagePath = obj.value(QStringLiteral("linuxImagePath")).toString();
    task.boardName = obj.value(QStringLiteral("boardName")).toString();
    task.target = obj.value(QStringLiteral("target")).toString(QStringLiteral("SD"));
    task.state = taskStateFromName(obj.value(QStringLiteral("state")).toString());
    task.stage = static_cast<TaskStage>(obj.value(QStringLiteral("stage")).toInt());
    task.percent = obj.value(QStringLiteral("percent")).toInt();
    task.exitCode = obj.value(QStringLiteral("exitCode")).toInt(-1);
    task.errorCode = flashErrorFromName(obj.value(QStringLiteral("errorCode")).toString());
    task.message = obj.value(QStringLiteral("message")).toString();
    task.bootChecked = obj.value(QStringLiteral("bootChecked")).toBool();
    task.logPath = obj.value(QStringLiteral("logPath")).toString();
    return task;
}

QString formatStamp()
{
    return QDateTime::currentDateTime().toString(QStringLiteral("HH:mm:ss "));
}

FlashError detectCode(const QVector<DeviceInfo>& devices, const QString& error)
{
    if (error.contains(QStringLiteral("未找到")))
        return FlashError::ToolMissing;
    if (devices.isEmpty())
        return FlashError::NoDevice;
    if (devices.size() > 1)
        return FlashError::MultiDevice;
    if (!isFlashableDevice(devices.first()))
        return FlashError::WrongDevice;
    return FlashError::None;
}

} // namespace

TaskManager::TaskManager(QObject* parent)
    : QObject(parent)
{
    connect(&m_uuu, &UUUAdapter::devicesReady, this, &TaskManager::onDevices);
    connect(&m_uuu, &UUUAdapter::output, this, &TaskManager::onOutput);
    connect(&m_uuu, &UUUAdapter::stageChanged, this, &TaskManager::onStage);
    connect(&m_uuu, &UUUAdapter::finished, this, &TaskManager::onFinished);
    connect(&m_uuu, &UUUAdapter::utilityFinished, this, &TaskManager::onUtilityFinished);
    connect(&m_uuu, &UUUAdapter::partitionsReady, this, &TaskManager::onPartitions);
    m_config.load();
    applyConfig();
    load();
}

AppConfig& TaskManager::config()
{
    return m_config;
}

void TaskManager::applyConfig()
{
    m_uuu.setTimeoutSeconds(m_config.timeoutSeconds());
    if (!m_config.uuuPath().isEmpty())
        m_uuu.setExecutable(m_config.uuuPath());
}

// silent=true 用于自动轮询：不置“检测中”、不刷按钮，只在结果变化时更新界面。
void TaskManager::detect(bool silent)
{
    if (isFlashing() || m_uuu.isRunning())
        return;
    m_detecting = !silent;
    if (!silent)
        emit activityChanged();
    m_uuu.listDevices();
}

QString TaskManager::submit(const FlashRequest& request)
{
    if (isFlashing() || m_uuu.isRunning() || !m_uuu.executableFound())
        return {};
    if (m_devices.size() != 1 || !isFlashableDevice(m_devices.first()))
        return {};

    const ChipConfig chip = m_config.chipConfig(m_devices.first().chip);
    const QString media = request.media.isEmpty() ? chip.mediaDefault
                                                : request.media.toLower();
    // 脚本来源优先级：自定义 .lst > 指定内置脚本名 > cfg [script] 里该介质的内置脚本。
    QString script = chip.scripts.value(media, chip.script);
    if (!request.scriptName.isEmpty())
        script = request.scriptName;
    if (!request.scriptPath.isEmpty())
        script = request.scriptPath;
    const QString bootloader = QFileInfo(request.bootloaderPath).absoluteFilePath();
    const QString image = QFileInfo(request.linuxImagePath).absoluteFilePath();
    if (!chip.valid || script.isEmpty() || !QFileInfo::exists(bootloader))
        return {};
    if (mediaNeedsImage(media) && !QFileInfo::exists(image))
        return {};

    TaskRecord task;
    task.id = QDateTime::currentDateTime().toString(QStringLiteral("yyyyMMdd_HHmmss_zzz"));
    task.startedAt = QDateTime::currentDateTime();
    task.device = m_devices.first();
    task.bootloaderPath = bootloader;
    task.linuxImagePath = image;
    task.boardName = request.boardName;
    task.target = mediaDisplayName(media);
    task.state = TaskState::Running;
    task.stage = TaskStage::WaitDevice;
    task.percent = 0;
    task.logPath = QDir(logDirectory()).filePath(task.id + QStringLiteral(".log"));
    QDir().mkpath(QFileInfo(task.logPath).absolutePath());

    if (m_log.isOpen())
        m_log.close();
    m_log.setFileName(task.logPath);
    if (!m_log.open(QIODevice::WriteOnly | QIODevice::Truncate | QIODevice::Text))
        m_lastOutput = QStringLiteral("无法写入日志");

    m_current = task;
    m_lastOutput.clear();
    m_cancelRequested = false;
    m_history.prepend(task);
    persist();
    emit taskChanged(task);

    FlashRequest command = request;
    command.bootloaderPath = bootloader;
    command.linuxImagePath = image;
    command.media = media;
    command.scriptName = script;
    command.target = mediaDisplayName(media);
    if (!mediaNeedsImage(media))
        command.linuxImagePath.clear();
    onOutput(QStringLiteral("开始烧录：脚本 %1").arg(command.scriptName));
    m_uuu.start(task.device, command);
    return task.id;
}

void TaskManager::verifyCrc(const FlashRequest& request)
{
    if (isFlashing() || m_uuu.isRunning() || !m_uuu.executableFound())
        return;
    const QString image = QFileInfo(request.linuxImagePath).absoluteFilePath();
    if (request.linuxImagePath.isEmpty() || !QFileInfo::exists(image))
        return;

    // 读回校验只支持 mmc 块设备（SD / eMMC）；NAND/QSPI/SPI NAND/NVMe 没有对应流程。
    const QString media = request.media.isEmpty() ? QStringLiteral("sd") : request.media.toLower();
    if (!mediaSupportsCrcVerify(media))
        return;
    const QString deviceVar = media == QLatin1String("emmc")
        ? QStringLiteral("${emmc_dev}") : QStringLiteral("${sd_dev}");

    const QString scriptDir = QDir(storageDir()).filePath(QStringLiteral("scripts"));
    QDir().mkpath(scriptDir);
    const QString scriptPath = QDir(scriptDir).filePath(QStringLiteral("verify_%1.lst").arg(media));
    {
        QFile file(scriptPath);
        if (!file.open(QIODevice::WriteOnly | QIODevice::Truncate))
            return;
        file.write(QStringLiteral(
            "uuu_version 1.5.243\n"
            "\n"
            "# @_image                | wic image to verify (read back and compare CRC32)\n"
            "\n"
            "FB: ucmd setenv fastboot_dev mmc\n"
            "FB: ucmd setenv mmcdev %1\n"
            "FB: ucmd mmc dev %1\n"
            "FB: crc -f _image -seek 0x800000 -skip 0x800000\n"
            "FB: done\n").arg(deviceVar).toUtf8());
    }

    m_utility = true;
    m_utilityTitle = QStringLiteral("读回校验");
    emit activityChanged();
    emit logLine(m_current ? m_current->id : QString(),
                  QStringLiteral("开始读回校验：uuu -b %1 %2（跳过前 8MB 启动区）").arg(scriptPath, image));
    m_uuu.runUtility({QStringLiteral("-t"), QString::number(m_config.timeoutSeconds()),
                       QStringLiteral("-b"), scriptPath, image},
                      QFileInfo(image).absolutePath());
}

void TaskManager::resetDevice()
{
    if (isFlashing() || m_uuu.isRunning() || !m_uuu.executableFound())
        return;
    m_utility = true;
    m_utilityTitle = QStringLiteral("重启设备");
    emit activityChanged();
    emit logLine(m_current ? m_current->id : QString(),
                  QStringLiteral("重启设备：uuu FB: reboot"));
    m_uuu.runUtility({QStringLiteral("-t"), QString::number(m_config.timeoutSeconds()),
                       QStringLiteral("FB:"), QStringLiteral("reboot")},
                      QDir::tempPath());
}

// 刷新 FAT 分区列表：主机侧解析所选 wic 镜像的分区表（板子刷的就是它，布局一致）。
// 板子停在 Fastboot 时再跑一次 mmc part：uuu 若能取到板子的真实输出，就用板子的覆盖。
void TaskManager::listFatPartitions(const QString& media)
{
    if (isFlashing() || m_uuu.isRunning() || !m_uuu.executableFound())
        return;
    const QString key = media.isEmpty() ? QStringLiteral("sd") : media.toLower();
    if (!mediaSupportsFat(key))
        return;

    m_partitions.clear();
    m_partitionsError.clear();
    const QString image = m_config.linuxImagePath();
    if (!image.isEmpty() && QFileInfo::exists(image))
        m_partitions = PartitionTable::parseImage(image);
    if (m_partitions.isEmpty())
        m_partitionsError = QStringLiteral("请先选好 Linux 镜像（.wic），分区表从镜像读取");

    const QVector<DeviceInfo> devices = m_devices;
    const bool fastboot = devices.size() == 1
        && devices.first().protocol.compare(QStringLiteral("FB"), Qt::CaseInsensitive) == 0;
    if (!fastboot) {
        // 板子不在 Fastboot：直接用镜像解析结果。
        emit partitionsChanged(m_partitions);
        emit activityChanged();
        return;
    }

    const QString deviceVar = key == QLatin1String("emmc")
        ? QStringLiteral("${emmc_dev}") : QStringLiteral("${sd_dev}");
    const QString scriptDir = QDir(storageDir()).filePath(QStringLiteral("scripts"));
    QDir().mkpath(scriptDir);
    const QString scriptPath = QDir(scriptDir).filePath(QStringLiteral("list_parts.lst"));
    {
        QFile file(scriptPath);
        if (!file.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
            emit partitionsChanged(m_partitions);
            emit activityChanged();
            return;
        }
        file.write(QStringLiteral(
            "uuu_version 1.5.243\n"
            "\n"
            "# 列出当前启动介质（mmc）的分区表，用于确定 FAT 分区号。\n"
            "FB: ucmd mmc dev %1\n"
            "FB: ucmd mmc part\n"
            "FB: done\n").arg(deviceVar).toUtf8());
    }

    m_utility = true;
    m_listingParts = true;
    m_utilityTitle = QStringLiteral("读取分区");
    emit activityChanged();
    emit logLine(m_current ? m_current->id : QString(),
                  QStringLiteral("读取 %1 分区表：uuu -b list_parts.lst")
                      .arg(mediaDisplayName(key)));
    m_uuu.listPartitions(scriptPath);
}

// 写入 FAT 分区文件：uuu -b fat_write <文件> mmc <设备号:分区号> <目标文件名>（要求板子在 Fastboot）。
void TaskManager::writeFatFile(const QString& filePath, const QString& media,
                              const QString& devicePartition, const QString& targetName)
{
    if (isFlashing() || m_uuu.isRunning() || !m_uuu.executableFound())
        return;
    if (filePath.isEmpty() || !QFileInfo::exists(filePath))
        return;
    const QString key = media.isEmpty() ? QStringLiteral("sd") : media.toLower();
    if (!mediaSupportsFat(key) || devicePartition.isEmpty())
        return;
    const QString name = targetName.isEmpty() ? QFileInfo(filePath).fileName() : targetName;

    m_utility = true;
    m_utilityTitle = QStringLiteral("写入 FAT 分区文件");
    emit activityChanged();
    emit logLine(m_current ? m_current->id : QString(),
                  QStringLiteral("写入 FAT 分区：uuu -b fat_write %1 mmc %2 %3")
                      .arg(QFileInfo(filePath).fileName(), devicePartition, name));
    m_uuu.runUtility({QStringLiteral("-t"), QString::number(m_config.timeoutSeconds()),
                       QStringLiteral("-b"), QStringLiteral("fat_write"),
                       QFileInfo(filePath).absoluteFilePath(),
                       QStringLiteral("mmc"), devicePartition, name},
                      QFileInfo(filePath).absolutePath());
}

void TaskManager::cancel(const QString& taskId)
{
    if (!m_current || m_current->id != taskId || m_current->state != TaskState::Running)
        return;
    m_cancelRequested = true;
    m_uuu.cancel();
}

void TaskManager::setBootChecked(const QString& taskId, bool checked)
{
    for (TaskRecord& task : m_history) {
        if (task.id != taskId || task.state != TaskState::Succeeded)
            continue;
        task.bootChecked = checked;
        if (m_current && m_current->id == taskId)
            m_current->bootChecked = checked;
        persist();
        emit taskChanged(task);
        return;
    }
}

void TaskManager::setExecutable(const QString& path)
{
    m_config.setUuuPath(path);
    m_uuu.setExecutable(path);
}

void TaskManager::beginQuit()
{
    m_quitting = true;
    if (m_current && m_current->state == TaskState::Running)
        cancel(m_current->id);
}

QVector<TaskRecord> TaskManager::history() const
{
    return m_history;
}

void TaskManager::reloadHistory()
{
    m_history.clear();
    load();
}

QVector<DeviceInfo> TaskManager::devices() const
{
    return m_devices;
}

QString TaskManager::detectError() const
{
    return m_detectError;
}

FlashError TaskManager::detectErrorCode() const
{
    return m_detectErrorCode;
}

bool TaskManager::isDetecting() const
{
    return m_detecting;
}

bool TaskManager::isFlashing() const
{
    return m_current && m_current->state == TaskState::Running;
}

bool TaskManager::isUtilityRunning() const
{
    return m_utility;
}

QString TaskManager::utilityTitle() const
{
    return m_utilityTitle;
}

QVector<FatPartition> TaskManager::partitions() const
{
    return m_partitions;
}

// 只返回按类型码识别出的 FAT 分区；识别不出（如 GPT）时返回空，由界面回退列出全部。
QVector<FatPartition> TaskManager::fatPartitions() const
{
    return OutputParser::fatPartitions(m_partitions);
}

QString TaskManager::partitionsError() const
{
    return m_partitionsError;
}

bool TaskManager::isListingPartitions() const
{
    return m_listingParts;
}

bool TaskManager::isQuitting() const
{
    return m_quitting;
}

QString TaskManager::storageDir() const
{
    const QString dir = m_config.dataDir();
    if (!dir.isEmpty()) {
        QDir().mkpath(dir);
        return dir;
    }
    return appStorageDir();
}

QString TaskManager::logDirectory() const
{
    const QString dir = m_config.logDir();
    return QDir::isAbsolutePath(dir) ? dir : QDir(storageDir()).filePath(dir);
}

void TaskManager::load()
{
    QByteArray data;
    {
        QFile file(QDir(storageDir()).filePath(QStringLiteral("tasks.json")));
        if (!file.open(QIODevice::ReadOnly))
            return;
        data = file.readAll();
    }
    const QJsonDocument doc = QJsonDocument::fromJson(data);
    if (!doc.isArray())
        return;
    bool dirty = false;
    for (const QJsonValue& value : doc.array()) {
        if (!value.isObject())
            continue;
        TaskRecord task = fromJson(value.toObject());
        if (task.id.isEmpty())
            continue;
        if (task.state == TaskState::Running) {
            task.state = TaskState::Failed;
            task.message = QStringLiteral("未完成");
            if (!task.endedAt.isValid())
                task.endedAt = QDateTime::currentDateTime();
            dirty = true;
        }
        m_history.push_back(task);
    }
    if (dirty)
        persist();
}

void TaskManager::persist()
{
    QJsonArray array;
    for (const TaskRecord& task : m_history)
        array.append(toJson(task));
    QSaveFile file(QDir(storageDir()).filePath(QStringLiteral("tasks.json")));
    if (!file.open(QIODevice::WriteOnly))
        return;
    file.write(QJsonDocument(array).toJson(QJsonDocument::Indented));
    file.commit();
}

void TaskManager::replaceHistory(const TaskRecord& task)
{
    for (TaskRecord& item : m_history) {
        if (item.id == task.id) {
            item = task;
            return;
        }
    }
    m_history.prepend(task);
}

void TaskManager::onDevices(QVector<DeviceInfo> devices, QString error)
{
    m_detecting = false;
    m_devices = devices;
    m_detectError = error;
    m_detectErrorCode = detectCode(devices, error);
    emit devicesChanged(devices);
    emit activityChanged();
}

void TaskManager::onPartitions(QVector<FatPartition> partitions, QString error)
{
    m_utility = false;
    m_listingParts = false;
    if (!partitions.isEmpty()) {
        // uuu 取到了板子的真实分区，用它覆盖镜像解析结果。
        m_partitions = partitions;
        m_partitionsError.clear();
    } else if (!error.isEmpty()) {
        m_partitionsError = error;
    }
    emit partitionsChanged(m_partitions);
    emit activityChanged();
}

void TaskManager::onOutput(const QString& line)
{
    if (!m_current || m_current->state != TaskState::Running)
        return;
    m_lastOutput = line;
    const QString stamped = formatStamp() + line;
    if (m_log.isOpen()) {
        m_log.write(stamped.toUtf8());
        m_log.write("\n", 1);
        m_log.flush();
    }
    emit logLine(m_current->id, stamped);
}

void TaskManager::onStage(TaskStage stage, int percent)
{
    if (!m_current || m_current->state != TaskState::Running)
        return;
    m_current->stage = stage;
    m_current->percent = percent;
    replaceHistory(*m_current);
    emit taskChanged(*m_current);
}

void TaskManager::onUtilityFinished(int exitCode, bool success, QString message)
{
    Q_UNUSED(exitCode);
    m_utility = false;
    emit activityChanged();
    emit utilityFinished(m_utilityTitle, success, message);
}

void TaskManager::onFinished(int exitCode, bool success, FlashError error)
{
    if (!m_current || m_current->state != TaskState::Running)
        return;
    m_current->endedAt = QDateTime::currentDateTime();
    m_current->exitCode = exitCode;
    if (m_cancelRequested || error == FlashError::Cancelled) {
        m_current->state = TaskState::Cancelled;
        m_current->errorCode = FlashError::Cancelled;
        m_current->message = QStringLiteral("已取消");
    } else if (success) {
        m_current->state = TaskState::Succeeded;
        m_current->errorCode = FlashError::None;
        m_current->stage = TaskStage::Finish;
        m_current->percent = 100;
        m_current->message.clear();
    } else {
        m_current->state = TaskState::Failed;
        m_current->errorCode = error == FlashError::None ? FlashError::FlashImageFailed : error;
        m_current->message = m_lastOutput.isEmpty() ? QStringLiteral("烧录失败") : m_lastOutput;
    }
    if (m_log.isOpen())
        m_log.close();
    m_cancelRequested = false;
    replaceHistory(*m_current);
    persist();
    const TaskRecord done = *m_current;
    emit taskChanged(done);
    if (!m_quitting)
        detect();
}
