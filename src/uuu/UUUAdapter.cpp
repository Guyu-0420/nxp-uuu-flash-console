#include "uuu/UUUAdapter.h"

#include "uuu/OutputParser.h"

#include <QCoreApplication>
#include <QDir>
#include <QFileInfo>
#include <QProcessEnvironment>
#include <QRegularExpression>
#include <QStandardPaths>
#include <QStringList>
#include <QTimer>

#if defined(Q_OS_UNIX)
#include <signal.h>
#include <unistd.h>
#endif

#if defined(Q_OS_WIN)
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif

namespace {

QString toolFileName()
{
#if defined(Q_OS_WIN)
    return QStringLiteral("uuu.exe");
#else
    return QStringLiteral("uuu");
#endif
}

QString missingToolText()
{
#if defined(Q_OS_WIN)
    return QStringLiteral("未找到 uuu.exe");
#else
    return QStringLiteral("未找到 uuu");
#endif
}

// 去掉 uuu 输出里的 ANSI 转义（如末尾的 `[?25h`），否则日志里会显示成乱码。
QString stripAnsi(QString text)
{
    static const QRegularExpression csi(QStringLiteral("\x1b\\[[0-9;?]*[ -/]*[@-~]"));
    text.remove(csi);
    static const QRegularExpression osc(QStringLiteral("\x1b][^\x07\x1b]*(?:\x07|\x1b\\)"));
    text.remove(osc);
    static const QRegularExpression twoChar(QStringLiteral("\x1b[@-Z\\-_]"));
    text.remove(twoChar);
    return text;
}

// uuu 的逐段进度行：crc / write 打印 `\rN%`（非 TTY 下只剩 `N%`），也可能是带进度条的一行。
// 命中返回 true 并把百分比写进 percent；普通输出行返回 false。
bool utilityPercentLine(const QString& line, int* percent)
{
    static const QRegularExpression re(QStringLiteral("^\\D*(\\d{1,3})\\s*%\\D*$"));
    const QRegularExpressionMatch match = re.match(line.trimmed());
    if (!match.hasMatch())
        return false;
    if (percent)
        *percent = qBound(0, match.captured(1).toInt(), 100);
    return true;
}

// 把失败的那条命令映射成中文原因与建议；识别不了返回空。
QString commandHint(const QString& command)
{
    // 只看命令名（第一个冒号之后），别把文件名里的关键字当命令：
    // `SDPS: boot -f ".../imx-boot-...-flash_singleboot"` 里的 "flash" 不是命令。
    // 用第一个冒号而不是最后一个：Windows 路径里的 `C:` 会把命令名切掉，
    // 结果 `SDPS: boot -f "C:\..."` 认不出来。
    QString cmd = command;
    const int colon = cmd.indexOf(QLatin1Char(':'));
    if (colon >= 0)
        cmd = cmd.mid(colon + 1);
    cmd = cmd.trimmed();
    // `FB: ucmd <U-Boot 命令>`：取 ucmd 之后的命令名。
    if (cmd.startsWith(QStringLiteral("ucmd "), Qt::CaseInsensitive))
        cmd = cmd.mid(5).trimmed();
    cmd = cmd.toLower();
    if (cmd.startsWith(QStringLiteral("saveenv")))
        return QStringLiteral(
            "原因：写 U-Boot 环境变量（saveenv）失败，常见于 eMMC Boot0 引导分区未使能，"
            "env 区不可写。\n"
            "说明：环境变量没保存不影响烧录，板子会用默认环境启动。");
    if (cmd.startsWith(QStringLiteral("partconf")))
        return QStringLiteral(
            "原因：设置 eMMC 启动分区（mmc partconf）失败，一般是控制器号不对或该设备不支持。\n"
            "建议：确认「eMMC 控制器总线号」与实际一致（i.MX95/93 eMMC=0，8MP eMMC=2）。");
    if (cmd.startsWith(QStringLiteral("sf probe")) || cmd.startsWith(QStringLiteral("sf ")))
        return QStringLiteral(
            "原因：探测 FlexSPI NOR 失败，一般是总线:片选不对。\n"
            "建议：确认「FlexSPI 总线与片选」（默认 0:0）。");
    if (cmd.startsWith(QStringLiteral("fatwrite")))
        return QStringLiteral(
            "原因：写入启动分区失败，一般是分区号不对，或该分区不是 FAT。\n"
            "建议：确认「启动分区号」，并保证该分区是 FAT32。");
    if (cmd.startsWith(QStringLiteral("mmc dev")))
        return QStringLiteral(
            "原因：切换 MMC 设备失败，目标介质不存在或控制器号不对。\n"
            "建议：确认控制器号与介质一致（SD=1，i.MX95/93 eMMC=0，8MP eMMC=2）。");
    if (cmd.startsWith(QStringLiteral("download")))
        return QStringLiteral(
            "原因：把文件下载到板子失败，一般是文件不存在或路径含特殊字符。\n"
            "建议：重新「选择…」指定文件，路径尽量不含中文与括号。");
    if (cmd == QStringLiteral("boot") || cmd.startsWith(QStringLiteral("boot "))) {
        // 引导镜像位填成了整卡镜像：SDPS: boot 读的是 imx-boot，不是 .wic/.img。
        if (command.contains(QStringLiteral(".wic"), Qt::CaseInsensitive))
            return QStringLiteral(
                "原因：引导镜像位置填成了整卡镜像（.wic）。SDPS: boot 需要的是 imx-boot 引导文件。\n"
                "建议：把「引导镜像文件」改成 imx-boot-*-flash_* 那个文件，整卡镜像填到「系统整卡镜像」。");
        return QStringLiteral(
            "原因：BootROM 加载启动文件后设备没重新枚举，两种可能：\n"
            "· 启动文件与板型不匹配（选错板型或介质）；\n"
            "· 板端 U-Boot 已正常起来，但起 USB/fastboot 失败（串口显示 USB init failed: -19）。\n"
            "建议：确认 bootloader 与板型一致（如 imx93evk 用 imx-boot-imx93evk-*），"
            "且 imx-boot 与整卡镜像来自同一个 BSP 发布"
            "（同一解压目录里的 uuu.auto 脚本可核对它引用的文件名）；"
            "换 USB 2.0 口与数据线后重试。");
    }
    if (cmd.startsWith(QStringLiteral("flash")))
        return QStringLiteral(
            "原因：写入存储失败，一般是介质或连接问题。\n"
            "建议：检查 USB 连接与线材，确认介质与拨码一致后重试。");
    return QString();
}

} // namespace

UUUAdapter::UUUAdapter(QObject* parent)
    : QObject(parent)
    , m_proc(new QProcess(this))
    , m_stageTimer(new QTimer(this))
{
    m_proc->setProcessChannelMode(QProcess::MergedChannels);
#if defined(Q_OS_WIN)
    m_proc->setCreateProcessArgumentsModifier([](QProcess::CreateProcessArguments* args) {
        args->flags |= CREATE_NEW_PROCESS_GROUP;
    });
#endif
    m_stageTimer->setSingleShot(true);
    connect(m_proc, &QProcess::readyRead, this, &UUUAdapter::drain);
    connect(m_proc, QOverload<int, QProcess::ExitStatus>::of(&QProcess::finished),
            this, &UUUAdapter::onFinished);
    connect(m_proc, &QProcess::errorOccurred, this, &UUUAdapter::onError);
    connect(m_stageTimer, &QTimer::timeout, this, &UUUAdapter::onStageTimeout);
}

void UUUAdapter::setExecutable(const QString& path)
{
    m_override = path;
}

QString UUUAdapter::executable() const
{
    return resolveExecutable();
}

bool UUUAdapter::executableFound() const
{
    return !resolveExecutable().isEmpty();
}

void UUUAdapter::setTimeoutSeconds(int seconds)
{
    m_timeoutSeconds = seconds > 0 ? seconds : 30;
}

QString UUUAdapter::resolveExecutable() const
{
    if (!m_override.isEmpty())
        return QFileInfo::exists(m_override) ? QFileInfo(m_override).absoluteFilePath() : QString();

    const QString name = toolFileName();
    const QString local = QDir(QCoreApplication::applicationDirPath()).filePath(name);
    if (QFileInfo::exists(local))
        return local;

    const QString env = qEnvironmentVariable("UUU_PATH");
    if (!env.isEmpty() && QFileInfo::exists(env))
        return QFileInfo(env).absoluteFilePath();

#if !defined(Q_OS_WIN)
    if (QFileInfo::exists(QStringLiteral("/usr/bin/uuu")))
        return QStringLiteral("/usr/bin/uuu");
#endif
    return QStandardPaths::findExecutable(name);
}

void UUUAdapter::listDevices()
{
    if (isRunning())
        return;
    const QString exe = resolveExecutable();
    if (exe.isEmpty()) {
        emit devicesReady({}, missingToolText());
        return;
    }
    ++m_runId;
    m_mode = Mode::List;
    m_buffer.clear();
    m_listText.clear();
    m_cancel = false;
    m_proc->setProgram(exe);
    m_proc->setArguments({QStringLiteral("-lsusb")});
    m_proc->setWorkingDirectory(QDir::tempPath());
    m_proc->start();
}

// 打印实际命令用；定义在文件后面。
static QString commandLineText(const QString& exe, const QStringList& args);

// 读分区表：跑 uuu -b <脚本>，脚本里 FB: ucmd mmc dev / mmc part，输出交给 parseMmcParts 解析。
void UUUAdapter::listPartitions(const QString& scriptPath, const QString& usb)
{
    if (isRunning())
        return;
    const QString exe = resolveExecutable();
    if (exe.isEmpty()) {
        emit partitionsReady({}, missingToolText());
        return;
    }
    ++m_runId;
    m_mode = Mode::ListParts;
    m_buffer.clear();
    m_listText.clear();
    m_cancel = false;
    const QStringList args{QStringLiteral("-m"), usb, QStringLiteral("-t"), QString::number(m_timeoutSeconds),
                          QStringLiteral("-b"), scriptPath};
    emit output(commandLineText(exe, args));
    m_proc->setProgram(exe);
    m_proc->setArguments(args);
    m_proc->setWorkingDirectory(QDir::tempPath());
    m_proc->start();
}

// 设备过滤：优先 `-ms <序列号>`（重新枚举后 USB 路径会变，序列号不变），
// 序列号不可用（空 / 占位 12345678）时退回 `-m <USB 路径>`。
QStringList UUUAdapter::deviceFilterArgs(const DeviceInfo& device)
{
    QStringList args;
    const QString serial = device.serial.trimmed();
    if (!serial.isEmpty() && serial != QLatin1String("12345678")) {
        args << QStringLiteral("-ms") << serial;
    } else if (!device.usbPath.isEmpty()) {
        args << QStringLiteral("-m") << device.usbPath;
    }
    return args;
}

// 把实际传给 uuu 的命令拼成一行，打到命令行输出里，方便核对。
static QString commandLineText(const QString& exe, const QStringList& args)
{
    QStringList shown;
    shown << QFileInfo(exe).fileName();
    for (const QString& arg : args)
        shown << (arg.contains(QLatin1Char(' ')) ? QStringLiteral("\"%1\"").arg(arg) : arg);
    return QStringLiteral("实际命令：%1").arg(shown.join(QLatin1Char(' ')));
}

void UUUAdapter::start(const DeviceInfo& device, const FlashRequest& request)
{
    if (isRunning())
        return;
    const QString exe = resolveExecutable();
    if (exe.isEmpty()) {
        emit output(missingToolText());
        emit finished(-1, false, FlashError::ToolMissing);
        return;
    }
    ++m_runId;
    m_mode = Mode::Flash;
    m_buffer.clear();
    m_cancel = false;
    m_timedOut = false;
    m_successEvidence = false;
    m_failureEvidence = false;
    m_permissionEvidence = false;
    m_verifyEvidence = false;
    m_stage = TaskStage::WaitDevice;
    m_failureStage = TaskStage::WaitDevice;
    m_lastCommand.clear();

    const QString script = request.scriptName.isEmpty() ? QStringLiteral("sd_all") : request.scriptName;
    QStringList args;
    args += deviceFilterArgs(device);
    if (m_timeoutSeconds > 0) {
        args << QStringLiteral("-t") << QString::number(m_timeoutSeconds)
             << QStringLiteral("-T") << QString::number(m_timeoutSeconds);
    }
    args << QStringLiteral("-b") << script
         << request.bootloaderPath;
    // NAND/QSPI/SPI NAND 只烧 Bootloader，镜像参数可省。
    if (!request.linuxImagePath.isEmpty())
        args << request.linuxImagePath;

    emit output(commandLineText(exe, args));
    m_proc->setProgram(exe);
    m_proc->setArguments(args);
    // NAND/QSPI/SPI NAND 只烧 Bootloader，没有镜像文件，工作目录退回 Bootloader 所在目录。
    const QString workDir = request.linuxImagePath.isEmpty()
        ? QFileInfo(request.bootloaderPath).absolutePath()
        : QFileInfo(request.linuxImagePath).absolutePath();
    m_proc->setWorkingDirectory(workDir);
    m_proc->start();
}

// 定制脚本烧录：与整卡烧录同走 Flash 模式（阶段解析 + 阶段超时 + 证据判定），
// 脚本与参数由界面决定。device 非空时按它过滤，一台板子一个进程（多板并烧）。
void UUUAdapter::startScript(const QString& scriptPath, const QStringList& arguments,
                             const DeviceInfo& device)
{
    if (isRunning())
        return;
    const QString exe = resolveExecutable();
    if (exe.isEmpty()) {
        emit output(missingToolText());
        emit finished(-1, false, FlashError::ToolMissing);
        return;
    }
    ++m_runId;
    m_mode = Mode::Flash;
    m_buffer.clear();
    m_cancel = false;
    m_timedOut = false;
    m_successEvidence = false;
    m_failureEvidence = false;
    m_permissionEvidence = false;
    m_verifyEvidence = false;
    m_stage = TaskStage::WaitDevice;
    m_failureStage = TaskStage::WaitDevice;
    m_lastCommand.clear();

    QStringList args;
    args += deviceFilterArgs(device);
    if (m_timeoutSeconds > 0) {
        args << QStringLiteral("-t") << QString::number(m_timeoutSeconds)
             << QStringLiteral("-T") << QString::number(m_timeoutSeconds);
    }
    args << QStringLiteral("-b") << scriptPath;
    args << arguments;

    emit output(commandLineText(exe, args));
    m_proc->setProgram(exe);
    m_proc->setArguments(args);
    m_proc->setWorkingDirectory(QFileInfo(scriptPath).absolutePath());
    m_proc->start();
}

void UUUAdapter::runUtility(const QStringList& args, const QString& workingDir)
{
    if (isRunning())
        return;
    const QString exe = resolveExecutable();
    if (exe.isEmpty()) {
        emit output(missingToolText());
        emit utilityFinished(-1, false, missingToolText());
        return;
    }
    ++m_runId;
    m_mode = Mode::Utility;
    m_buffer.clear();
    m_cancel = false;
    m_timedOut = false;
    m_utilityError.clear();
    m_utilityLast.clear();
    emit output(commandLineText(exe, args));
    emit utilityProgress(0);
    m_proc->setProgram(exe);
    m_proc->setArguments(args);
    m_proc->setWorkingDirectory(workingDir.isEmpty() ? QDir::tempPath() : workingDir);
    m_proc->start();
}

void UUUAdapter::cancel()
{
    // 烧录、解包、utility（读回校验 / 手动命令 / 重启）都能停；
    // utility 卡在 Fastboot 等待时，用户只能靠这里强制结束 uuu。
    if (!isRunning() || m_mode == Mode::Idle)
        return;
    m_cancel = true;
    m_stageTimer->stop();
    const int runId = m_runId;
    const qint64 pid = m_proc->processId();
#if defined(Q_OS_WIN)
    bool sent = false;
    if (pid > 0 && AttachConsole(static_cast<DWORD>(pid))) {
        SetConsoleCtrlHandler(nullptr, TRUE);
        sent = GenerateConsoleCtrlEvent(CTRL_BREAK_EVENT, static_cast<DWORD>(pid));
        FreeConsole();
    }
    if (!sent)
        m_proc->terminate();
#elif defined(Q_OS_UNIX)
    if (pid > 0)
        ::kill(static_cast<pid_t>(pid), SIGINT);
    else
        m_proc->terminate();
#else
    m_proc->terminate();
#endif
    QTimer::singleShot(2000, this, [this, runId] {
        if (runId == m_runId && isRunning())
            m_proc->kill();
    });
}

bool UUUAdapter::isRunning() const
{
    return m_proc->state() != QProcess::NotRunning;
}

void UUUAdapter::drain()
{
    m_buffer += QString::fromLocal8Bit(m_proc->readAll());
    m_buffer.replace(QStringLiteral("\r\n"), QStringLiteral("\n"));
    m_buffer.replace(QLatin1Char('\r'), QLatin1Char('\n'));
    m_buffer = stripAnsi(m_buffer);
    int pos = 0;
    while ((pos = m_buffer.indexOf(QLatin1Char('\n'))) >= 0) {
        const QString line = m_buffer.left(pos).trimmed();
        m_buffer.remove(0, pos + 1);
        if (!line.isEmpty())
            handleLine(line);
    }
}

void UUUAdapter::handleLine(const QString& line)
{
    if (m_mode == Mode::List) {
        m_listText += line;
        m_listText += QLatin1Char('\n');
        return;
    }
    if (m_mode == Mode::ListParts) {
        m_listText += line;
        m_listText += QLatin1Char('\n');
        emit output(line);
        return;
    }
    if (m_mode == Mode::Utility) {
        // 逐段进度只更新进度条，不刷进日志，否则几百行百分比会淹没输出。
        int percent = 0;
        if (utilityPercentLine(line, &percent)) {
            emit utilityProgress(percent);
            return;
        }
        emit output(line);
        if (line.startsWith(QStringLiteral("Error:"), Qt::CaseInsensitive))
            m_utilityError = line;
        m_utilityLast = line;
        return;
    }
    if (m_mode != Mode::Flash)
        return;

    emit output(line);
    // 记住最后一条命令：失败时用它定位到具体步骤（uuu 只报 Fail，不给原因）。
    const int cmdAt = line.indexOf(QStringLiteral("Start Cmd:"));
    if (cmdAt >= 0) {
        const QString command = line.mid(cmdAt + 10).trimmed();
        if (!command.isEmpty())
            m_lastCommand = command;
    }
    const LineEffect effect = OutputParser::parseLine(line);
    if (effect.permissionEvidence)
        m_permissionEvidence = true;
    if (effect.verifyEvidence)
        m_verifyEvidence = true;
    if (effect.failureEvidence) {
        if (!m_failureEvidence)
            m_failureStage = m_stage;
        m_failureEvidence = true;
    }
    if (effect.successEvidence)
        m_successEvidence = true;
    if (!effect.matched)
        return;
    const int percent = effect.hasPercent ? effect.percent : OutputParser::stageStartPercent(effect.stage);
    setStage(effect.stage, percent);
}

void UUUAdapter::setStage(TaskStage stage, int percent)
{
    const bool changed = stage != m_stage;
    m_stage = stage;
    if (stage == TaskStage::WaitFastboot) {
        if (changed && m_timeoutSeconds > 0)
            m_stageTimer->start(m_timeoutSeconds * 1000);
    } else {
        m_stageTimer->stop();
    }
    emit stageChanged(stage, percent);
}

void UUUAdapter::onStageTimeout()
{
    if (!isRunning() || m_mode != Mode::Flash || m_stage != TaskStage::WaitFastboot)
        return;
    m_timedOut = true;
    emit output(QStringLiteral("等待 Fastboot 超时"));
    m_proc->kill();
}

FlashError UUUAdapter::classifyFailure() const
{
    if (m_permissionEvidence)
        return FlashError::PermissionDenied;
    if (m_verifyEvidence)
        return FlashError::VerifyFailed;
    const TaskStage stage = m_failureEvidence ? m_failureStage : m_stage;
    switch (stage) {
    case TaskStage::WaitFastboot:
        return FlashError::WaitFastbootTimeout;
    case TaskStage::FlashImage:
    case TaskStage::Finish:
        return FlashError::FlashImageFailed;
    case TaskStage::LoadBootloader:
    case TaskStage::WaitDevice:
    default:
        return FlashError::LoadBootloaderFailed;
    }
}

// 失败原因分析：定位失败步骤 + 给中文原因与建议。界面直接展示，不用用户翻日志。
QString UUUAdapter::failureDetail(FlashError error) const
{
    QStringList lines;
    if (!m_lastCommand.isEmpty())
        lines << QStringLiteral("失败步骤：%1").arg(m_lastCommand);
    const QString hint = commandHint(m_lastCommand);
    if (!hint.isEmpty())
        lines << hint;
    else if (error != FlashError::None)
        lines << QStringLiteral("原因：%1。").arg(flashErrorText(error));
    return lines.join(QLatin1Char('\n'));
}

void UUUAdapter::onFinished(int exitCode, QProcess::ExitStatus status)
{
    drain();
    if (!m_buffer.trimmed().isEmpty()) {
        handleLine(m_buffer.trimmed());
        m_buffer.clear();
    }
    m_stageTimer->stop();

    const Mode mode = m_mode;
    const bool cancelled = m_cancel;
    const bool timedOut = m_timedOut;
    const bool successEvidence = m_successEvidence;
    const bool failureEvidence = m_failureEvidence;
    m_mode = Mode::Idle;
    m_cancel = false;
    m_timedOut = false;

    if (mode == Mode::List) {
        const QVector<DeviceInfo> devices = OutputParser::parseLsusb(m_listText);
        m_listText.clear();
        QString error;
        if ((status != QProcess::NormalExit || exitCode != 0) && devices.isEmpty())
            error = QStringLiteral("检测失败");
        emit devicesReady(devices, error);
        return;
    }
    if (mode == Mode::ListParts) {
        const QVector<FatPartition> partitions = OutputParser::parseMmcParts(m_listText);
        m_listText.clear();
        QString error;
        if (status != QProcess::NormalExit || exitCode != 0 || partitions.isEmpty())
            error = QStringLiteral("读取分区失败");
        emit partitionsReady(partitions, error);
        return;
    }
    if (mode == Mode::Utility) {
        const bool ok = !cancelled && status == QProcess::NormalExit && exitCode == 0
            && m_utilityError.isEmpty();
        // 失败时优先给 uuu 的 Error 行；没有就退回最后一行输出（如 `Fail (0.004s)`）。
        const QString message = cancelled ? QStringLiteral("已取消。")
                                         : (ok ? m_utilityLast
                                               : (m_utilityError.isEmpty() ? m_utilityLast : m_utilityError));
        m_utilityError.clear();
        m_utilityLast.clear();
        emit utilityFinished(exitCode, ok, message);
        return;
    }
    if (mode == Mode::Flash) {
        if (cancelled) {
            emit finished(exitCode, false, FlashError::Cancelled);
            return;
        }
        if (timedOut) {
            emit finished(exitCode, false, FlashError::WaitFastbootTimeout);
            return;
        }
        const bool ok = status == QProcess::NormalExit && exitCode == 0
            && successEvidence && !failureEvidence;
        emit finished(exitCode, ok, ok ? FlashError::None : classifyFailure());
    }
}

void UUUAdapter::onError(QProcess::ProcessError error)
{
    if (error != QProcess::FailedToStart || m_mode == Mode::Idle)
        return;
    const Mode mode = m_mode;
    m_mode = Mode::Idle;
    m_stageTimer->stop();
    if (mode == Mode::List) {
        m_listText.clear();
        emit devicesReady({}, QStringLiteral("无法启动 uuu"));
        return;
    }
    if (mode == Mode::ListParts) {
        m_listText.clear();
        emit partitionsReady({}, QStringLiteral("无法启动 uuu"));
        return;
    }
    if (mode == Mode::Utility) {
        emit utilityFinished(-1, false, QStringLiteral("无法启动 uuu"));
        return;
    }
    emit output(QStringLiteral("无法启动 uuu"));
    const FlashError code = m_cancel ? FlashError::Cancelled : FlashError::PermissionDenied;
    emit finished(-1, false, code);
}
