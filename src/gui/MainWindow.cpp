#include "gui/MainWindow.h"

#include "gui/AppIcon.h"
#include "gui/ReleasePanel.h"
#include "gui/ReleaseApiPanel.h"
#include "gui/TaskHistoryDialog.h"
#include "task/BspPackage.h"
#include "uuu/OutputParser.h"
#include "uuu/ScriptBuilder.h"

#include <QCheckBox>
#include <QComboBox>
#include <QCoreApplication>
#include <QCryptographicHash>
#include <QDateTime>
#include <QDesktopServices>
#include <QDir>
#include <QFile>
#include <QFileDialog>
#include <QProcess>
#include <QRegularExpression>
#include <QFileInfo>
#include <QFont>
#include <QFormLayout>
#include <QFrame>
#include <QGridLayout>
#include <QGroupBox>
#include <QHBoxLayout>
#include <QIcon>
#include <QInputDialog>
#include <QMenuBar>
#include <QMessageBox>
#include <QNetworkReply>
#include <QNetworkRequest>
#include <QJsonDocument>
#include <QJsonObject>
#include <QJsonArray>
#include <QSaveFile>
#include <QScrollArea>
#include <QScrollBar>
#include <QBrush>
#include <QColor>
#include <QSignalBlocker>
#include <QSizePolicy>
#include <QStandardItem>
#include <QStandardItemModel>
#include <QStandardPaths>
#include <QStorageInfo>
#include <QTabBar>
#include <QTabWidget>
#include <QTextStream>
#include <QTimer>
#include <QToolButton>
#include <QUrl>
#include <QMap>
#include <algorithm>
#include <QVBoxLayout>

namespace {

QString durationText(const QDateTime& start, const QDateTime& end)
{
    qint64 seconds = start.secsTo(end);
    if (seconds < 0)
        seconds = 0;
    return QStringLiteral("%1分%2秒").arg(seconds / 60).arg(seconds % 60);
}

QWidget* fieldPair(const QString& name, QLabel** value)
{
    auto box = new QWidget;
    auto layout = new QHBoxLayout(box);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->setSpacing(6);
    auto title = new QLabel(name);
    title->setStyleSheet(QStringLiteral("color:#667085;"));
    *value = new QLabel(QStringLiteral("—"));
    (*value)->setStyleSheet(QStringLiteral("font-weight:600;"));
    layout->addWidget(title);
    layout->addWidget(*value);
    return box;
}

void paintStep(QLabel* label, const QString& title, const QString& mode)
{
    QString text = title;
    QString style = QStringLiteral("color:#98a2b3;background:#f2f4f7;border-radius:4px;padding:6px 8px;");
    if (mode == QLatin1String("done")) {
        text = QStringLiteral("✓ ") + title;
        style = QStringLiteral("color:#067647;background:#ecfdf3;border-radius:4px;padding:6px 8px;");
    } else if (mode == QLatin1String("current")) {
        style = QStringLiteral("color:#0f6b4c;background:#e8f6f0;border-radius:4px;padding:6px 8px;font-weight:600;");
    } else if (mode == QLatin1String("failed")) {
        text = QStringLiteral("× ") + title;
        style = QStringLiteral("color:#b42318;background:#fef3f2;border-radius:4px;padding:6px 8px;font-weight:600;");
    }
    label->setText(text);
    label->setStyleSheet(style);
}

// 读分区表 / 写 FAT 都要求板子停在 Fastboot（刚烧录完就是）。
bool isFastbootDevice(const DeviceInfo& device)
{
    return device.protocol.compare(QStringLiteral("FB"), Qt::CaseInsensitive) == 0;
}

// 把配置里的拨码文字压短，统一成「开关名 = 各位」：
//   「SW1301-1 = 1，-2 = 1，-3 = 0，-4 = 0（…）」→「SW1301=1100」
//   「SW4 = x 0 0 1（Serial Downloader）」→「SW4=x001」
// 前一种写法按开关编号 1→N 排位，与实物一致；官方手册从最高位写起（第 4 位在最左），
// 顺序正好相反，界面上另给一行说明（见 dipOrderNote）。
QString compactSwitch(const QString& text)
{
    QString head = text;
    const int at = head.indexOf(QStringLiteral("（"));
    if (at >= 0)
        head = head.left(at);
    head.remove(QLatin1Char(' '));
    head = head.trimmed();

    const int dash = head.indexOf(QLatin1Char('-'));
    if (dash > 0) {
        const QString name = head.left(dash);
        QMap<int, QString> bits;
        const QStringList parts = head.mid(dash + 1).split(QStringLiteral("，"), Qt::SkipEmptyParts);
        bool ok = !parts.isEmpty();
        for (const QString& part : parts) {
            const int eq = part.indexOf(QLatin1Char('='));
            if (eq <= 0) {
                ok = false;
                break;
            }
            QString key = part.left(eq);
            key.remove(QLatin1Char('-'));
            bool numOk = false;
            const int index = key.toInt(&numOk);
            if (!numOk) {
                ok = false;
                break;
            }
            bits.insert(index, part.mid(eq + 1));
        }
        if (ok && !bits.isEmpty()) {
            QString compact;
            for (const QString& bit : bits)
                compact += bit;
            return QStringLiteral("%1=%2").arg(name, compact);
        }
    }
    return head;
}

// 拨码位序说明：上面那种按「-1 = x，-2 = y」写的板子，界面按开关编号 1→N 显示，
// 与实物一致；官方手册从最高位写起，顺序相反，容易看错，所以显式说明。
QString dipOrderNote(const BoardProfile& board)
{
    const QStringList switches{board.switchSd, board.switchEmmc, board.switchDownload};
    for (const QString& item : switches) {
        if (item.contains(QLatin1Char('-')))
            return QStringLiteral("位序按开关编号 1→N，官方手册从最高位写起");
    }
    return QString();
}

// 拨码与串口的关系：只有拨到启动介质才会打启动日志，拨到串行下载不打。
QString serialDipGuide(const BoardProfile& board)
{
    QStringList boot;
    if (!board.switchSd.isEmpty())
        boot << QStringLiteral("SD %1").arg(compactSwitch(board.switchSd));
    if (!board.switchEmmc.isEmpty())
        boot << QStringLiteral("eMMC %1").arg(compactSwitch(board.switchEmmc));
    QString text;
    if (!boot.isEmpty())
        text = QStringLiteral("拨到启动介质（%1）板子才会启动、才会往串口打启动日志。")
                   .arg(boot.join(QStringLiteral(" / ")));
    if (!board.switchDownload.isEmpty()) {
        if (!text.isEmpty())
            text += QLatin1Char('\n');
        text += QStringLiteral("拨到串行下载（%1）串口什么都不输出，"
                               "这是「打开串口没反应」最常见的原因。")
                    .arg(compactSwitch(board.switchDownload));
    }
    const QString note = dipOrderNote(board);
    if (!note.isEmpty())
        text += QStringLiteral("\n%1。").arg(note);
    return text;
}

// 定制脚本页的拨码提示：目标介质和 UUU 下载各拨到哪。
QString presetDipGuide(const BoardProfile& board)
{
    QStringList items;
    if (!board.switchSd.isEmpty())
        items << QStringLiteral("SD %1").arg(compactSwitch(board.switchSd));
    if (!board.switchEmmc.isEmpty())
        items << QStringLiteral("eMMC %1").arg(compactSwitch(board.switchEmmc));
    if (!board.switchDownload.isEmpty())
        items << QStringLiteral("UUU 烧录 %1").arg(compactSwitch(board.switchDownload));
    if (items.isEmpty())
        return QString();
    QString text = QStringLiteral("拨码：%1").arg(items.join(QStringLiteral(" / ")));
    const QString note = dipOrderNote(board);
    if (!note.isEmpty())
        text += QStringLiteral("（%1）").arg(note);
    return text;
}

// 引导镜像与整卡镜像填反了没有：返回空串表示没问题，否则是给用户看的中文提示。
// uuu 只会报「等待 Fastboot 超时」，看不出根因，所以烧录前直接拦下来。
QString swappedFilesWarning(const QString& bootloader, const QString& image)
{
    const bool bootIsWhole = ScriptPreset::looksLikeWholeCardImage(bootloader);
    const bool imageIsBoot = ScriptPreset::looksLikeBootloader(image);
    if (!bootIsWhole && !imageIsBoot)
        return QString();
    QStringList lines;
    lines << QStringLiteral("这两个文件可能填反了：");
    if (bootIsWhole)
        lines << QStringLiteral("· 「引导镜像文件」填的是整卡镜像：%1")
                     .arg(QDir::toNativeSeparators(bootloader));
    if (imageIsBoot)
        lines << QStringLiteral("· 「系统整卡镜像」填的是引导镜像：%1")
                     .arg(QDir::toNativeSeparators(image));
    lines << QStringLiteral("引导镜像应选 imx-boot-*-flash_* 那个文件，"
                            "整卡镜像应选 .wic（或 .img）那个文件，对调后再试。");
    return lines.join(QLatin1Char('\n'));
}

// 定制脚本参数里引导镜像 / 整卡镜像填反了没有：按参数名+说明判断角色，再看值的类型。
QString swappedPresetFilesWarning(const ScriptPreset::Preset& preset,
                                  const QMap<QString, QString>& values)
{
    QString bootloader;
    QString image;
    for (const ScriptPreset::Param& param : preset.params) {
        if (!ScriptPreset::isFilePath(param))
            continue;
        const QString key = (param.name + QLatin1Char(' ') + param.description).toLower();
        const QString value = values.value(param.name);
        if (value.isEmpty())
            continue;
        const bool bootRole = key.contains(QStringLiteral("boot"))
            || key.contains(QStringLiteral("引导")) || key.contains(QStringLiteral("flash"));
        const bool imageRole = key.contains(QStringLiteral("image"))
            || key.contains(QStringLiteral("整卡")) || key.contains(QStringLiteral("系统"));
        if (bootRole && !imageRole)
            bootloader = value;
        else if (imageRole && !bootRole)
            image = value;
    }
    return swappedFilesWarning(bootloader, image);
}

} // namespace

MainWindow::MainWindow(QWidget* parent)
    : QMainWindow(parent)
{
    setWindowTitle(QStringLiteral("NXP UUU Flash Console"));
    setWindowIcon(QIcon(appIconPixmap(64)));
    resize(1240, 820);
    setMinimumSize(1000, 640);
    buildUi();
    loadSettings();

    connect(&m_tasks, &TaskManager::taskChanged, this, &MainWindow::onTask);
    connect(&m_tasks, &TaskManager::logLine, this, &MainWindow::onLog);
    connect(&m_tasks, &TaskManager::devicesChanged, this, [this] { updateUi(); });
    m_utilityTimer = new QTimer(this);
    m_utilityTimer->setInterval(1000);
    connect(m_utilityTimer, &QTimer::timeout, this, [this] { updateUi(); });
    connect(&m_tasks, &TaskManager::activityChanged, this, [this] {
        // utility（读回校验 / 手动命令 / 重启）运行时每秒刷新状态，让「已等待 Ns」能走。
        if (m_tasks.isUtilityRunning()) {
            if (!m_utilityClock.isValid())
                m_utilityClock.start();
            m_utilityTimer->start();
        } else {
            m_utilityTimer->stop();
            m_utilityClock.invalidate();
            m_utilityPercent = -1;
        }
        updateUi();
    });
    connect(&m_tasks, &TaskManager::utilityProgress, this, [this](int percent) {
        m_utilityPercent = percent;
        updateUi();
    });
    connect(&m_tasks, &TaskManager::utilityFinished, this, &MainWindow::onUtility);
    connect(m_detectBtn, &QPushButton::clicked, this, &MainWindow::detect);
    connect(m_startBtn, &QPushButton::clicked, this, &MainWindow::startFlash);
    connect(m_enterBootloaderBtn, &QPushButton::clicked, this, &MainWindow::enterBootloader);
    connect(m_opBox, QOverload<int>::of(&QComboBox::currentIndexChanged),
            this, [this](int) { updateUi(); });
    connect(m_cancelBtn, &QPushButton::clicked, this, [this] {
        if (m_extractor.isRunning())
            m_extractor.cancel();
        else if (m_tasks.isUtilityRunning())
            m_tasks.cancelUtility();
        else
            m_tasks.cancelAll();
    });
    connect(m_boardBox, &QComboBox::currentIndexChanged, this, [this] {
        m_tasks.config().setBoardId(m_boardBox->currentData().toString());
        updateUi();
    });
    connect(&m_extractor, &BspExtractor::output, this,
            [this](const QString& text) { m_log->appendPlainText(text); });
    connect(&m_extractor, &BspExtractor::finished, this, &MainWindow::onExtractFinished);
    connect(m_bootBrowse, &QPushButton::clicked, this, &MainWindow::chooseBootloader);
    connect(m_linuxBrowse, &QPushButton::clicked, this, &MainWindow::chooseLinux);
    connect(m_bootEdit, &QLineEdit::textChanged, this, [this] { saveFiles(); updateUi(); });
    connect(m_linuxEdit, &QLineEdit::textChanged, this, [this] { saveFiles(); updateUi(); });
    connect(m_bootCheck, &QCheckBox::toggled, this, [this](bool checked) {
        if (!m_task.id.isEmpty())
            m_tasks.setBootChecked(m_task.id, checked);
    });
    connect(m_verifyBtn, &QPushButton::clicked, this, &MainWindow::startVerify);
    connect(m_resetBtn, &QPushButton::clicked, this, [this] {
        m_utilityResult->clear();
        m_tasks.resetDevice();
    });
    connect(&m_tasks, &TaskManager::partitionsChanged, this, [this] { onPartitionsChanged(); });


    reloadPresets();
    updateStages(TaskStage::WaitDevice, TaskState::Idle);
    updateResult(m_task);
    updateUi();
    if (m_tasks.config().apiEnabled()) {
        m_api = new FlashApiServer(&m_tasks, this);
        const auto port = static_cast<quint16>(m_tasks.config().apiPort());
        if (!m_api->listen(port))
            m_log->appendPlainText(QStringLiteral("本机 API 未启动：%1").arg(m_api->errorString()));
    }
    m_tasks.detect();
}

void MainWindow::buildUi()
{
    auto menu = menuBar()->addMenu(QStringLiteral("菜单"));
    menu->addAction(QStringLiteral("导入配置…"), this, &MainWindow::importConfig);
    menu->addAction(QStringLiteral("导出配置…"), this, &MainWindow::exportConfig);
    menu->addAction(QStringLiteral("任务记录"), this, &MainWindow::openHistory);
    menu->addAction(QStringLiteral("数据保存位置…"), this, &MainWindow::chooseDataDir);
    menu->addAction(QStringLiteral("UUU 路径"), this, &MainWindow::chooseUuu);
    menu->addAction(QStringLiteral("下载 UUU"), this, &MainWindow::downloadUuu);
    menu->addAction(QStringLiteral("进入串行下载"), this, &MainWindow::goMaskrom);
    menu->addAction(QStringLiteral("打开镜像下载页"), this, &MainWindow::openDownloadPage);
    menu->addAction(QStringLiteral("打开入门指南"), this, &MainWindow::openGettingStarted);
    menu->addAction(QStringLiteral("脚本写法说明"), this, &MainWindow::openScriptDoc);
    menu->addAction(QStringLiteral("功能说明"), this, [this] {
        if (m_tabs && m_guideTab)
            m_tabs->setCurrentWidget(m_guideTab);
    });
    menu->addAction(QStringLiteral("关于"), this, &MainWindow::about);

    auto central = new QWidget(this);
    auto root = new QVBoxLayout(central);
    root->setContentsMargins(16, 10, 16, 12);
    root->setSpacing(8);
    setCentralWidget(central);
    setStyleSheet(QStringLiteral(
        "QMainWindow, QMenuBar { background:#f3f4f6; color:#1f2933; font-size:13px; }"
        "QWidget { color:#1f2933; font-size:13px; }"
        "QGroupBox { background:#ffffff; border:1px solid #e4e7ec; border-radius:10px; margin-top:18px; padding:8px 12px 10px 12px; font-weight:600; }"
        "QGroupBox::title { subcontrol-origin:margin; subcontrol-position:top left; left:12px; padding:0; background:transparent; color:#1f2933; }"
        "QLineEdit { background:#ffffff; border:1px solid #cfd6e0; border-radius:6px; padding:5px 8px; font-weight:400; }"
        "QLineEdit:focus { border:1px solid #0f6b4c; }"
        "QPlainTextEdit { background:#ffffff; border:1px solid #e4e7ec; border-radius:8px; padding:8px; font-family:Consolas, \"Microsoft YaHei UI\", monospace; font-weight:400; }"
        "QComboBox { background:#ffffff; border:1px solid #cfd6e0; border-radius:6px; padding:4px 8px; font-weight:400; }"
        "QComboBox::drop-down { border:none; width:24px; }"
        "QLabel { background:transparent; font-weight:400; }"
        "QPushButton { background:#ffffff; border:1px solid #c5ced9; border-radius:6px; padding:6px 14px; font-weight:400; }"
        "QPushButton:hover { background:#f9fafb; border:1px solid #98a2b3; }"
        "QPushButton:pressed { background:#eef2f6; }"
        "QPushButton:disabled { color:#98a2b3; background:#f2f4f7; border:1px solid #e4e7ec; }"
        "QPushButton#startButton { background:#0f6b4c; color:#ffffff; border:1px solid #0f6b4c; font-weight:600; padding:6px 18px; }"
        "QPushButton#startButton:hover { background:#0d5c41; }"
        "QPushButton#startButton:pressed { background:#0b4f38; }"
        "QPushButton#startButton:disabled { background:#d8e5df; color:#6b7c75; border:1px solid #d8e5df; }"
        "QProgressBar { border:1px solid #e4e7ec; border-radius:6px; background:#eef1f5; text-align:center; height:20px; font-weight:400; }"
        "QProgressBar::chunk { background:#0f6b4c; border-radius:5px; }"
        "QCheckBox { font-weight:400; }"
        "QTabWidget::pane { border:none; background:transparent; }"
        "QTabBar::tab { background:#e4e7ec; border:none; padding:6px 16px; margin-right:4px; border-top-left-radius:6px; border-top-right-radius:6px; }"
        "QTabBar::tab:selected { background:#ffffff; font-weight:600; }"
        "QListWidget { background:#ffffff; border:1px solid #e4e7ec; border-radius:10px; padding:6px; outline:none; }"
        "QListWidget::item { padding:10px 8px; border-radius:6px; }"
        "QListWidget::item:selected { background:#e8f6f0; color:#0f6b4c; }"
        "QTextEdit#guideHow { background:#ffffff; border:none; font-size:13px; }"
        "QMenu { background:#ffffff; border:1px solid #e4e7ec; }"));

    auto header = new QHBoxLayout;
    header->setSpacing(12);
    auto logo = new QLabel;
    QPixmap logoPixmap = appIconPixmap(80);
    logoPixmap.setDevicePixelRatio(2.0);
    logo->setPixmap(logoPixmap);
    logo->setFixedSize(40, 40);
    header->addWidget(logo, 0, Qt::AlignVCenter);
    auto titleCol = new QVBoxLayout;
    titleCol->setSpacing(1);
    auto appTitle = new QLabel(QStringLiteral("NXP UUU Flash Console"));
    appTitle->setStyleSheet(QStringLiteral("font-size:13px;font-weight:600;color:#101828;"));
    auto appSubtitle = new QLabel(QStringLiteral("状态栏显示当前步骤"));
    appSubtitle->setStyleSheet(QStringLiteral("color:#667085;font-weight:400;"));
    titleCol->addWidget(appTitle);
    titleCol->addWidget(appSubtitle);
    header->addLayout(titleCol);
    header->addStretch(1);
    root->addLayout(header);

    m_banner = new QLabel(QStringLiteral("步骤 1：拨码置于串行下载，USB 接下载口，上电。"));
    m_banner->setMinimumHeight(28);
    m_banner->setWordWrap(true);
    m_banner->setAlignment(Qt::AlignVCenter | Qt::AlignLeft);
    m_banner->setContentsMargins(10, 2, 10, 2);
    root->addWidget(m_banner);

    auto deviceBox = new QGroupBox(QStringLiteral("设备"));
    auto deviceLayout = new QVBoxLayout(deviceBox);
    auto deviceRow = new QHBoxLayout;
    m_dot = new QLabel;
    m_dot->setFixedSize(10, 10);
    deviceRow->addWidget(m_dot, 0, Qt::AlignVCenter);
    auto connectionState = new QLabel;
    connectionState->setObjectName(QStringLiteral("connectionState"));
    connectionState->setStyleSheet(QStringLiteral("font-weight:600;"));
    deviceRow->addWidget(connectionState);
    deviceRow->addWidget(fieldPair(QStringLiteral("状态"), &m_chip));
    m_protocol = new QLabel;
    m_usb = new QLabel;
    deviceRow->addWidget(fieldPair(QStringLiteral("协议"), &m_protocol));
    deviceRow->addWidget(fieldPair(QStringLiteral("USB"), &m_usb));
    deviceRow->addStretch(1);
    m_detectBtn = new QPushButton(QStringLiteral("检测设备"));
    deviceRow->addWidget(m_detectBtn);
    deviceLayout->addLayout(deviceRow);
    m_hint = new QLabel;
    m_hint->setWordWrap(true);
    m_hint->setStyleSheet(QStringLiteral("color:#b42318;font-weight:400;"));
    deviceLayout->addWidget(m_hint);
    deviceBox->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Maximum);

    m_tabs = new QTabWidget;
    m_tabs->setDocumentMode(true);
    connect(m_tabs, &QTabWidget::currentChanged, this, [this](int) { updateUi(); });
    auto flashTab = new QWidget;
    auto flashLayout = new QVBoxLayout(flashTab);
    flashLayout->setContentsMargins(0, 8, 0, 0);
    flashLayout->setSpacing(0);

    auto configBox = new QGroupBox(QStringLiteral("整机烧录配置"));
    configBox->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Expanding);
    auto configForm = new QFormLayout(configBox);
    configForm->setLabelAlignment(Qt::AlignRight | Qt::AlignVCenter);
    configForm->setFieldGrowthPolicy(QFormLayout::ExpandingFieldsGrow);
    configForm->setHorizontalSpacing(16);
    configForm->setVerticalSpacing(6);

    m_boardBox = new QComboBox;
    configForm->addRow(QStringLiteral("板型"), m_boardBox);
    m_importBtn = nullptr;
    m_exportBtn = nullptr;

    m_bootEdit = new QLineEdit(this);
    m_bootEdit->hide();
    m_linuxEdit = new QLineEdit(this);
    m_linuxEdit->hide();

    auto fileName = [](const QString& text) {
        auto label = new QLabel(text);
        label->setStyleSheet(QStringLiteral("font-weight:600;"));
        label->setTextInteractionFlags(Qt::TextSelectableByMouse);
        return label;
    };
    m_bootName = fileName(QStringLiteral("未选择"));
    m_linuxName = fileName(QStringLiteral("未选择"));
    m_bootBrowse = new QPushButton(QStringLiteral("更换…"));
    m_linuxBrowse = new QPushButton(QStringLiteral("更换…"));
    m_bootBrowse->setToolTip(QStringLiteral("替换单个文件。"));
    m_linuxBrowse->setToolTip(m_bootBrowse->toolTip());

    m_bootMissing = new QLabel;
    m_bootMissing->setStyleSheet(QStringLiteral("color:#b42318;font-weight:400;"));
    m_linuxMissing = new QLabel;
    m_linuxMissing->setStyleSheet(QStringLiteral("color:#b42318;font-weight:400;"));

    auto bootRow = new QHBoxLayout;
    bootRow->addWidget(m_bootName, 1);
    bootRow->addWidget(m_bootBrowse);
    auto bootWrap = new QVBoxLayout;
    bootWrap->setSpacing(2);
    bootWrap->addLayout(bootRow);
    bootWrap->addWidget(m_bootMissing);

    auto linuxRow = new QHBoxLayout;
    linuxRow->addWidget(m_linuxName, 1);
    linuxRow->addWidget(m_linuxBrowse);
    auto linuxWrap = new QVBoxLayout;
    linuxWrap->setSpacing(2);
    linuxWrap->addLayout(linuxRow);
    linuxWrap->addWidget(m_linuxMissing);

    m_mediaBox = new QComboBox;
    m_mediaBox->setToolTip(QStringLiteral(
        "SD、eMMC、NVMe 写入整卡镜像；NAND、QSPI、SPI NAND 仅写入启动文件。"));
    auto targetRow = new QHBoxLayout;
    targetRow->addWidget(m_mediaBox);
    targetRow->addStretch(1);
    configForm->addRow(QStringLiteral("目标介质"), targetRow);
    connect(m_mediaBox, QOverload<int>::of(&QComboBox::currentIndexChanged), this, [this](int) {
        if (!m_mediaBox->currentData().isValid())
            return;
        m_tasks.config().setMediaId(m_mediaBox->currentData().toString());
        // 换介质时脚本回到该介质的默认脚本（自定义脚本不受影响）。
        if (m_customScriptPath.isEmpty())
            m_scriptChoice.clear();
        updateUi();
    });

    // 「脚本」行：默认跟随目标介质，可改成该芯片的其它内置脚本或自定义 .lst。
    m_scriptBox = new QComboBox;
    m_scriptBox->setToolTip(QStringLiteral(
        "默认用配置文件里该介质的脚本。选「自定义脚本文件…」才会改用一个 .lst。"));
    m_scriptShowBtn = new QPushButton(QStringLiteral("查看脚本…"));
    m_scriptShowBtn->setToolTip(QStringLiteral(
        "看当前脚本的实际内容：自定义 .lst 用默认程序打开；内置脚本用 uuu -bshow 打印到日志。"));
    m_scriptUploadBtn = new QPushButton(QStringLiteral("上传自定义脚本…"));
    m_scriptUploadBtn->setToolTip(QStringLiteral(
        "选择本机的 .lst 脚本文件，用它代替配置文件里的脚本（优先级最高）。"));
    m_scriptHint = new QLabel;
    m_scriptHint->setWordWrap(true);
    m_scriptHint->setStyleSheet(QStringLiteral("color:#667085;font-weight:400;"));
    auto scriptRow = new QHBoxLayout;
    scriptRow->setSpacing(8);
    scriptRow->addWidget(m_scriptBox, 1);
    scriptRow->addWidget(m_scriptShowBtn);
    scriptRow->addWidget(m_scriptUploadBtn);
    auto scriptWrap = new QVBoxLayout;
    scriptWrap->setSpacing(2);
    scriptWrap->addLayout(scriptRow);
    scriptWrap->addWidget(m_scriptHint);
    configForm->addRow(QStringLiteral("脚本"), scriptWrap);
    connect(m_scriptBox, QOverload<int>::of(&QComboBox::currentIndexChanged),
            this, &MainWindow::onScriptChanged);
    connect(m_scriptShowBtn, &QPushButton::clicked, this, &MainWindow::showScriptContents);
    connect(m_scriptUploadBtn, &QPushButton::clicked, this, &MainWindow::chooseCustomScript);

    m_extractTimer = new QTimer(this);
    m_extractTimer->setInterval(1000);
    connect(m_extractTimer, &QTimer::timeout, this, [this] {
        if (m_extractor.isRunning())
            m_hint->setText(QStringLiteral("正在解包，已用 %1 秒…")
                                .arg(m_extractStart.secsTo(QDateTime::currentDateTime())));
    });
    m_extractTimer->start();
    // 自动轮询设备：板子上电 / 拨码变化后界面自动更新，不需要手动点『检测设备』。
    m_autoDetectTimer = new QTimer(this);
    m_autoDetectTimer->setInterval(5000);
    connect(m_autoDetectTimer, &QTimer::timeout, this, [this] {
        // 烧录时不检测（读回 / 重启期间 uuu 在跑，TaskManager::detect 自己会挡）。
        if (m_tasks.isFlashing() || m_tasks.isDetecting())
            return;
        m_tasks.detect(true);
    });
    m_autoDetectTimer->start();
    m_versionHint = new QLabel;
    m_versionHint->setWordWrap(true);
    m_versionHint->setStyleSheet(QStringLiteral("color:#667085;font-weight:400;"));
    configForm->addRow(QStringLiteral("启动文件"), bootWrap);
    configForm->addRow(QStringLiteral("系统镜像"), linuxWrap);
    m_autoVerify = new QCheckBox(QStringLiteral("烧录成功后自动读回校验（CRC）"));
    m_autoVerify->setToolTip(QStringLiteral(
        "勾选后，整批烧录成功时自动读回校验；NAND / SPI NAND 不支持，会自动跳过。"));
    m_autoVerify->setChecked(m_tasks.config().verifyAfterFlash());
    connect(m_autoVerify, &QCheckBox::toggled, this, [this](bool checked) {
        m_tasks.config().setVerifyAfterFlash(checked);
    });
    configForm->addRow(QStringLiteral("烧录后"), m_autoVerify);
    configForm->addRow(QString(), m_versionHint);

    m_fatBox = new QGroupBox(QStringLiteral("更新启动分区文件"));
    m_fatBox->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Preferred);
    auto fatLayout = new QVBoxLayout(m_fatBox);
    fatLayout->setSpacing(8);

    auto fatHelp = new QLabel(QStringLiteral(
        "操作顺序：连接板卡 → 准备板卡 → 选择文件和分区 → 确认写入"));
    fatHelp->setStyleSheet(QStringLiteral("color:#175cd3;font-weight:600;"));
    fatHelp->setWordWrap(true);
    fatLayout->addWidget(fatHelp);

    m_fatStatus = new QLabel(QStringLiteral("请连接板卡并检测设备。"));
    m_fatStatus->setWordWrap(true);
    m_fatStatus->setStyleSheet(QStringLiteral("color:#667085;font-weight:400;"));
    fatLayout->addWidget(m_fatStatus);

    auto fatForm = new QFormLayout;
    fatForm->setLabelAlignment(Qt::AlignRight | Qt::AlignVCenter);
    fatForm->setHorizontalSpacing(12);

    m_fatDevice = new QLabel(QStringLiteral("—"));
    m_fatDevice->setStyleSheet(QStringLiteral("color:#344054;font-weight:400;"));
    fatForm->addRow(QStringLiteral("目标设备"), m_fatDevice);

    m_fatMedia = new QLabel(QStringLiteral("—"));
    m_fatMedia->setStyleSheet(QStringLiteral("color:#344054;font-weight:400;"));
    fatForm->addRow(QStringLiteral("目标介质"), m_fatMedia);

    m_fatPartBox = new QComboBox;
    m_fatPartBox->setPlaceholderText(QStringLiteral("等待读取板端分区"));
    m_fatPartBox->setEnabled(false);
    fatForm->addRow(QStringLiteral("目标分区"), m_fatPartBox);

    // 更新内容：单选，决定写进 FAT 分区的目标文件名。
    m_fatKernelBtn = new QToolButton;
    m_fatKernelBtn->setText(QStringLiteral("内核 Image"));
    m_fatDtbBtn = new QToolButton;
    m_fatDtbBtn->setText(QStringLiteral("设备树 DTB"));
    m_fatOtherBtn = new QToolButton;
    m_fatOtherBtn->setText(QStringLiteral("其他文件"));
    for (QToolButton* btn : {m_fatKernelBtn, m_fatDtbBtn, m_fatOtherBtn}) {
        btn->setCheckable(true);
        btn->setAutoExclusive(true);
    }
    m_fatKernelBtn->setChecked(true);
    auto contentRow = new QHBoxLayout;
    contentRow->setSpacing(8);
    contentRow->addWidget(m_fatKernelBtn);
    contentRow->addWidget(m_fatDtbBtn);
    contentRow->addWidget(m_fatOtherBtn);
    contentRow->addStretch(1);
    fatForm->addRow(QStringLiteral("更新内容"), contentRow);

    m_fatLocalLabel = new QLabel(QStringLiteral("未选择"));
    m_fatLocalLabel->setStyleSheet(QStringLiteral("color:#667085;font-weight:400;"));
    m_fatLocalLabel->setWordWrap(true);
    m_fatChooseBtn = new QPushButton(QStringLiteral("选择文件…"));
    auto localRow = new QHBoxLayout;
    localRow->setSpacing(8);
    localRow->addWidget(m_fatLocalLabel, 1);
    localRow->addWidget(m_fatChooseBtn);
    fatForm->addRow(QStringLiteral("本地文件"), localRow);

    fatLayout->addLayout(fatForm);

    m_fatReadBtn = new QPushButton(QStringLiteral("读取板卡分区"));
    m_fatReadBtn->setToolTip(QStringLiteral(
        "设备停在 Fastboot 时读取分区表（mmc part）。单个 FAT 分区自动选中。"));
    m_fatConfirmBtn = new QPushButton(QStringLiteral("确认写入"));
    m_fatConfirmBtn->setToolTip(QStringLiteral(
        "把所选本地文件写入 FAT 分区根目录（uuu -b fat_write）。只支持根目录。"));
    auto fatActions = new QHBoxLayout;
    fatActions->setSpacing(8);
    fatActions->addWidget(m_fatReadBtn);
    fatActions->addStretch(1);

    fatLayout->addLayout(fatActions);

    connect(m_fatReadBtn, &QPushButton::clicked, this, &MainWindow::refreshFatPartitions);
    connect(m_fatChooseBtn, &QPushButton::clicked, this, &MainWindow::onFatChooseFile);
    connect(m_fatConfirmBtn, &QPushButton::clicked, this, &MainWindow::onFatConfirm);

    m_verifyBtn = new QPushButton(QStringLiteral("读回校验（CRC）"));
    m_resetBtn = new QPushButton(QStringLiteral("重启设备"));
    m_utilityResult = new QLabel;
    m_utilityResult->setWordWrap(true);
    m_utilityResult->setStyleSheet(QStringLiteral("color:#667085;font-weight:400;"));

    auto taskBox = new QGroupBox(QStringLiteral("烧录任务"));
    taskBox->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Expanding);
    auto taskLayout = new QVBoxLayout(taskBox);

    // 步骤 1：进入 Bootloader（前提：拨码置于串行下载、已选启动文件）。
    auto enterBootRow = new QHBoxLayout;
    m_enterBootloaderBtn = new QPushButton(QStringLiteral("准备板卡（加载 Bootloader）"));
    m_enterBootloaderBtn->setToolTip(QStringLiteral(
        "拨码置于串行下载、上电后点这里：uuu -b spl 只把 Bootloader 送进内存并进 Fastboot，不写存储。"));
    m_enterBootloaderStatus = new QLabel(QStringLiteral("板子没进 Fastboot 时先点这里。"));
    m_enterBootloaderStatus->setWordWrap(true);
    m_enterBootloaderStatus->setStyleSheet(QStringLiteral("color:#667085;font-weight:400;"));
    enterBootRow->addWidget(m_enterBootloaderBtn);
    enterBootRow->addWidget(m_enterBootloaderStatus, 1);
    taskLayout->addLayout(enterBootRow);

    // 步骤 2：烧录方式（整卡烧录 / 分区烧录）。
    auto opRow = new QHBoxLayout;
    opRow->addWidget(new QLabel(QStringLiteral("烧录方式")));
    m_opBox = new QComboBox;
    m_opBox->addItem(QStringLiteral("整机烧录"), QStringLiteral("all"));
    m_opBox->addItem(QStringLiteral("分区烧录"), QStringLiteral("fat"));
    m_opBox->setToolTip(QStringLiteral(
        "整机烧录写入系统镜像。分区文件更新只写入选定的启动分区文件。"));
    opRow->addWidget(m_opBox, 1);
    taskLayout->addLayout(opRow);
    // 分区烧录的分区/文件选择就放在烧录方式下面，选中才显示。
    taskLayout->addWidget(m_fatBox);

    m_jobKind = new QLabel(QStringLiteral("整机烧录"));
    m_jobKind->setStyleSheet(QStringLiteral("font-size:13px;font-weight:600;color:#101828;"));
    m_jobDetail = new QLabel;
    m_jobDetail->setWordWrap(true);
    m_jobDetail->setStyleSheet(QStringLiteral("color:#344054;"));
    m_jobScript = new QLabel;
    m_jobScript->setWordWrap(true);
    m_jobScript->setStyleSheet(QStringLiteral("color:#667085;"));
    taskLayout->addWidget(m_jobKind);
    m_jobKind->hide();
    taskLayout->addWidget(m_jobDetail);
    taskLayout->addWidget(m_jobScript);
    m_jobScript->hide();
    auto actions = new QHBoxLayout;
    m_startBtn = new QPushButton(QStringLiteral("开始整机烧录"));
    m_startBtn->setObjectName(QStringLiteral("startButton"));
    m_startBtn->setMinimumHeight(48);
    m_startBtn->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
    m_cancelBtn = new QPushButton(QStringLiteral("取消"));
    actions->addWidget(m_startBtn, 1);
    actions->addWidget(m_fatConfirmBtn, 1);
    actions->addWidget(m_cancelBtn);

    // 阶段条 + 进度条：放在三个烧录方式下面，右列留给烧录脚本。
    auto progressBox = new QGroupBox(QStringLiteral("烧录进度"));
    progressBox->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Preferred);
    auto progressLayout = new QVBoxLayout(progressBox);
    auto steps = new QHBoxLayout;
    steps->setSpacing(6);
    m_stageTitles = {
        QStringLiteral("加载 Bootloader"),
        QStringLiteral("等待 Fastboot"),
        QStringLiteral("写入镜像"),
        QStringLiteral("完成")
    };
    for (const QString& title : m_stageTitles) {
        auto label = new QLabel(title);
        label->setAlignment(Qt::AlignCenter);
        m_steps.push_back(label);
        steps->addWidget(label, 1);
    }
    progressLayout->addLayout(steps);

    m_progress = new QProgressBar;
    m_progress->setRange(0, 100);
    m_progress->setValue(0);
    m_progress->setFormat(QStringLiteral("当前步骤 %p%"));
    progressLayout->addWidget(m_progress);
    // 烧录进度放在三个烧录方式下面。


    m_result = new QLabel(QStringLiteral("—"));
    m_result->setWordWrap(true);
    m_result->setStyleSheet(QStringLiteral("font-weight:400;"));


    m_bootCheck = new QCheckBox(QStringLiteral("已断电，从介质启动，串口能进入系统"));
    m_bootCheck->setVisible(false);
    taskLayout->addWidget(m_bootCheck);

    // 烧录完停在 Fastboot 时用：读回校验 / 重启设备。
    auto utilityRow = new QHBoxLayout;
    utilityRow->addWidget(m_verifyBtn);
    utilityRow->addWidget(m_resetBtn);
    utilityRow->addStretch(1);
    taskLayout->addLayout(utilityRow);
    taskLayout->addWidget(m_utilityResult);

    m_sdInfo = new QLabel;
    m_sdInfo->setWordWrap(true);
    m_sdInfo->setStyleSheet(QStringLiteral("color:#667085;font-weight:400;"));
    m_sdInfo->setToolTip(QStringLiteral("来自本机的烧录记录（tasks.json），不是从 SD 卡读取。"));
    taskLayout->addWidget(m_sdInfo);

    // 右列只放实际烧录脚本：自定义 .lst 显示文件内容，内置脚本显示要执行的 uuu 命令。
    auto jobScriptBox = new QGroupBox(QStringLiteral("烧录脚本"));
    jobScriptBox->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Expanding);
    auto jobScriptLayout = new QVBoxLayout(jobScriptBox);
    m_jobScriptView = new QPlainTextEdit;
    m_jobScriptView->setObjectName(QStringLiteral("jobScriptView"));
    m_jobScriptView->setReadOnly(true);
    m_jobScriptView->setLineWrapMode(QPlainTextEdit::NoWrap);
    jobScriptLayout->addWidget(m_jobScriptView);

    // 左列：设备 + 烧录配置 + 烧录任务 + 分区烧录；右列：烧录脚本。
    auto leftCol = new QWidget;
    auto leftLayout = new QVBoxLayout(leftCol);
    leftLayout->setContentsMargins(0, 0, 0, 0);
    leftLayout->setSpacing(10);
    leftLayout->addWidget(deviceBox);
    leftLayout->addWidget(configBox);
    leftLayout->addWidget(taskBox, 1);

    auto pageCols = new QWidget;
    auto columns = new QHBoxLayout(pageCols);
    columns->setContentsMargins(0, 0, 0, 0);
    columns->setSpacing(10);
    columns->addWidget(leftCol, 3);
    auto scriptToggle = new QToolButton;
    scriptToggle->setText(QStringLiteral("查看烧录脚本"));
    scriptToggle->setCheckable(true);
    scriptToggle->setArrowType(Qt::RightArrow);
    scriptToggle->setToolButtonStyle(Qt::ToolButtonTextBesideIcon);
    jobScriptBox->setVisible(false);
    connect(scriptToggle, &QToolButton::toggled, this, [jobScriptBox, scriptToggle](bool shown) {
        jobScriptBox->setVisible(shown);
        scriptToggle->setArrowType(shown ? Qt::DownArrow : Qt::RightArrow);
    });
    taskLayout->insertWidget(0, scriptToggle);
    auto modeHeading = new QLabel;
    auto flowHint = new QLabel(QStringLiteral("连接板卡 → 选择文件 → 确认目标 → 开始"));
    flowHint->setWordWrap(true);
    flowHint->setObjectName(QStringLiteral("taskFlowHint"));
    flowHint->setStyleSheet(QStringLiteral("color:#175cd3;"));
    taskLayout->insertWidget(0, flowHint);
    modeHeading->setStyleSheet(QStringLiteral("font-size:17px;font-weight:600;color:#101828;"));
    taskLayout->insertWidget(0, modeHeading);
    auto applyModeLayout = [this, configBox, configForm, linuxWrap, scriptWrap, scriptToggle, modeHeading] {
        const bool partition = currentOp() == QStringLiteral("fat");
        configBox->setTitle(partition ? QStringLiteral("板卡与目标介质") : QStringLiteral("整机烧录配置"));
        modeHeading->setText(partition ? QStringLiteral("分区文件更新") : QStringLiteral("整机烧录"));
        configForm->setRowVisible(linuxWrap, !partition);
        configForm->setRowVisible(scriptWrap, !partition);
        configForm->setRowVisible(m_autoVerify, !partition);
        configForm->setRowVisible(m_versionHint, !partition);
        scriptToggle->setVisible(!partition);
        if (partition) scriptToggle->setChecked(false);
    };
    connect(m_opBox, &QComboBox::currentIndexChanged, this, applyModeLayout);
    applyModeLayout();

    columns->addWidget(jobScriptBox, 2);

    // 整个页面放进滚动区：窗口变小时内部滚动，各模块保持自然尺寸，不互相挤压。
    // 显式给出可收缩的最小高度：否则滚动区会把内容的 minimumSizeHint 传给窗口，窗口就再也缩不小。
    auto flashPage = new QWidget;
    auto pageLayout = new QVBoxLayout(flashPage);
    pageLayout->setContentsMargins(0, 0, 0, 0);
    pageLayout->setSpacing(8);
    pageLayout->addWidget(pageCols, 1);
    m_flashScroll = new QScrollArea;
    m_flashScroll->setWidgetResizable(true);
    m_flashScroll->setFrameShape(QFrame::NoFrame);
    m_flashScroll->setWidget(flashPage);
    m_flashScroll->setMinimumHeight(200);
    flashLayout->addWidget(m_flashScroll, 1);
    auto footer = new QWidget;
    auto footerLayout = new QVBoxLayout(footer);
    footerLayout->setContentsMargins(0, 4, 0, 0);
    footerLayout->setSpacing(4);
    footerLayout->addWidget(progressBox);
    footerLayout->addWidget(m_result);
    auto outcome = new QLabel(QStringLiteral("写入：未开始    校验：未执行    重启验证：未执行"));
    outcome->setObjectName(QStringLiteral("taskOutcome"));
    outcome->setWordWrap(true);
    outcome->setStyleSheet(QStringLiteral("color:#475467;"));
    footerLayout->addWidget(outcome);
    footerLayout->addLayout(actions);
    flashLayout->addWidget(footer);

    // 调试工具开关放在面板上方：展开的面板在开关下方，不会“弹在上面”。
    auto diagnosticsRow = new QHBoxLayout;
    diagnosticsRow->setContentsMargins(0, 8, 0, 0);
    diagnosticsRow->addWidget(new QLabel(QStringLiteral("调试工具")));
    pageLayout->addLayout(diagnosticsRow);

    auto logPanel = new QWidget;
    auto logLayout = new QVBoxLayout(logPanel);
    logLayout->setContentsMargins(8, 8, 8, 8);
    auto logActions = new QHBoxLayout;
    logActions->addStretch(1);
    auto clearBtn = new QPushButton(QStringLiteral("清空"));
    auto exportBtn = new QPushButton(QStringLiteral("导出"));
    logActions->addWidget(clearBtn);
    logActions->addWidget(exportBtn);
    logLayout->addLayout(logActions);
    m_log = new QPlainTextEdit;
    m_log->setReadOnly(true);
    m_log->setMinimumHeight(180);
    m_log->setMaximumBlockCount(5000);
    m_log->setStyleSheet(QStringLiteral(
        "font-family:Consolas,\"Microsoft YaHei UI\",monospace;font-size:13px;"));
    logLayout->addWidget(m_log, 1);
    // 手动命令：设备停在 Fastboot 时可直接发一条 U-Boot 命令（如 saveenv）。
    // 自动烧录失败后也能用它手动补救，自动 / 手动两条路都有。
    auto manualRow = new QHBoxLayout;
    manualRow->setSpacing(6);
    m_manualEdit = new QLineEdit;
    m_manualEdit->setPlaceholderText(
        QStringLiteral("手动命令（设备须停在 Fastboot），如 saveenv / mmc dev 0；也支持 -lsusb 等 uuu 命令"));
    m_manualEdit->setToolTip(QStringLiteral("普通命令走 FB: ucmd；以 - 开头或 FB:/SDP: 等阶段命令按 uuu 原样执行。"));
    m_manualSendBtn = new QPushButton(QStringLiteral("发送命令"));
    manualRow->addWidget(new QLabel(QStringLiteral("手动命令")));
    manualRow->addWidget(m_manualEdit, 1);
    manualRow->addWidget(m_manualSendBtn);
    logLayout->addLayout(manualRow);
    connect(m_manualSendBtn, &QPushButton::clicked, this, &MainWindow::sendManualCommand);
    connect(m_manualEdit, &QLineEdit::returnPressed, this, &MainWindow::sendManualCommand);

    auto quickRow = new QHBoxLayout;
    auto quickGroup = new QComboBox;
    quickGroup->addItems({QStringLiteral("Linux 串口"), QStringLiteral("U-Boot 串口"),
                          QStringLiteral("Fastboot / UUU"), QStringLiteral("Fastboot / 恢复操作")});
    auto quickCommand = new QComboBox;
    auto quickRun = new QPushButton(QStringLiteral("执行所选命令"));
    quickRow->addWidget(new QLabel(QStringLiteral("快捷测试")));
    quickRow->addWidget(quickGroup);
    quickRow->addWidget(quickCommand, 1);
    quickRow->addWidget(quickRun);
    logLayout->addLayout(quickRow);
    auto quickHint = new QLabel;
    quickHint->setWordWrap(true);
    logLayout->addWidget(quickHint);

    auto populateCommands = [quickCommand](int group) {
        quickCommand->clear();
        auto add = [quickCommand](const char* label, const char* command) {
            quickCommand->addItem(QString::fromUtf8(label), QString::fromLatin1(command));
        };
        switch (group) {
        case 0:
            add("检查 NAND / NOR 探测日志", "dmesg | grep -Ei 'nand|nor'");
            add("查看 MTD 分区", "cat /proc/mtd");
            add("查看块设备和容量", "lsblk");
            add("查看已挂载文件系统", "mount");
            add("查看内核版本", "uname -a");
            add("查看内核启动参数", "cat /proc/cmdline");
            add("查看网络接口", "ip addr");
            add("查看内存", "cat /proc/meminfo");
            break;
        case 1:
            add("列出 MMC 设备", "mmc list");
            add("查看当前 MMC 信息", "mmc info");
            add("查看当前 MMC 分区", "mmc part");
            add("查看启动参数", "printenv bootargs");
            add("查看 U-Boot 版本", "version");
            add("列出可用命令", "help");
            break;
        case 2:
            add("列出 USB 设备（uuu -lsusb）", "-lsusb");
            add("列出 MMC 设备", "mmc list");
            add("查看当前 MMC 信息", "mmc info");
            add("查看当前 MMC 分区", "mmc part");
            add("查看启动参数", "printenv bootargs");
            add("查看 U-Boot 版本", "version");
            add("列出可用命令", "help");
            break;
        case 3:
            add("切换到 MMC 设备 0", "mmc dev 0");
            add("恢复默认环境（内存中）", "env default -a");
            add("保存当前环境到存储", "saveenv");
            break;
        }
    };
    auto updateQuickHint = [quickGroup, quickCommand, quickHint] {
        const int group = quickGroup->currentIndex();
        const QString context = group == 0 ? QStringLiteral("先在串口登录 Linux，确认出现 shell 提示符。")
            : group == 1 ? QStringLiteral("先确认串口显示 U-Boot 提示符 =>。")
            : QStringLiteral("设备须停在 Fastboot。UUU 显示执行状态，板端打印请查看调试串口。");
        quickHint->setText(context + QStringLiteral("\n命令：") + quickCommand->currentData().toString());
    };
    connect(quickCommand, &QComboBox::currentIndexChanged, this, updateQuickHint);
    connect(quickGroup, &QComboBox::currentIndexChanged, this, populateCommands);
    populateCommands(quickGroup->currentIndex());
    connect(quickRun, &QPushButton::clicked, this, [this, quickGroup, quickCommand] {
        const int group = quickGroup->currentIndex();
        const QString command = quickCommand->currentData().toString();
        if (group < 2) {
            openFlashDiagnostic(m_serialDiagnostic);
            if (!m_serial.isOpen()) {
                QMessageBox::information(this, QStringLiteral("快捷测试"),
                    QStringLiteral("请先打开调试串口，确认板端提示符后再执行。"));
                return;
            }
            m_serial.send(command, QStringLiteral("CR"));
            onSerialReceived(command + QStringLiteral("\n"));
            return;
        }
        if (group == 3 && QMessageBox::question(this, QStringLiteral("确认恢复操作"),
                QStringLiteral("在设备上执行 %1？\n%2").arg(command, quickCommand->currentText()))
                != QMessageBox::Yes)
            return;
        m_tasks.sendManualCommand(command);
    });

    connect(clearBtn, &QPushButton::clicked, m_log, &QPlainTextEdit::clear);
    connect(exportBtn, &QPushButton::clicked, this, &MainWindow::exportLog);

    m_flashTab = flashTab;
    m_tabs->addTab(flashTab, QStringLiteral("烧录"));

    // 定制脚本：预设（presets/ 下的 .uuu / .lst）→ 参数（可选 / 不可选）→ 脚本预览 → 直接烧录。
    m_presetTab = new QWidget;
    auto presetTabLayout = new QVBoxLayout(m_presetTab);
    presetTabLayout->setContentsMargins(0, 8, 0, 0);
    presetTabLayout->setSpacing(10);

    // 上下排：预设 + 参数在上，脚本预览在下（横向并排会留大片空白）。
    auto presetCols = new QWidget;
    auto presetLayout = new QVBoxLayout(presetCols);
    presetLayout->setContentsMargins(0, 0, 0, 0);
    presetLayout->setSpacing(10);

    auto presetLeft = new QWidget;
    auto presetLeftLayout = new QVBoxLayout(presetLeft);
    presetLeftLayout->setContentsMargins(0, 0, 0, 0);
    presetLeftLayout->setSpacing(8);

    auto presetRow = new QHBoxLayout;
    presetRow->setSpacing(8);
    presetRow->addWidget(new QLabel(QStringLiteral("预设")));
    m_presetBox = new QComboBox;
    m_presetModel = new QStandardItemModel(m_presetBox);
    m_presetBox->setModel(m_presetModel);
    m_presetBox->setToolTip(QStringLiteral(
        "只列 presets/ 目录下的 .uuu / .lst 模板（数据目录 + exe 同目录）。"));
    presetRow->addWidget(m_presetBox, 1);
    m_presetReloadBtn = new QPushButton(QStringLiteral("刷新"));
    presetRow->addWidget(m_presetReloadBtn);
    // 新人不知道 DTB 怎么选：一键跳到「功能说明」的设备树条目。
    auto* presetDocBtn = new QPushButton(QStringLiteral("说明"));
    presetDocBtn->setToolTip(QStringLiteral("看「定制脚本」说明（含设备树 DTB）"));
    presetRow->addWidget(presetDocBtn);
    presetLeftLayout->addLayout(presetRow);

    auto presetParamBox = new QGroupBox(QStringLiteral("参数"));
    presetParamBox->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Expanding);
    m_presetParamForm = new QFormLayout(presetParamBox);
    m_presetParamForm->setLabelAlignment(Qt::AlignRight | Qt::AlignVCenter);
    m_presetParamForm->setFieldGrowthPolicy(QFormLayout::ExpandingFieldsGrow);
    presetLeftLayout->addWidget(presetParamBox, 1);

    auto presetHint = new QLabel(QStringLiteral(
        "参数不会填？点上方「说明」看「定制脚本」。"));
    presetHint->setWordWrap(true);
    presetHint->setStyleSheet(QStringLiteral("color:#667085;font-weight:400;"));
    presetLeftLayout->addWidget(presetHint);

    m_presetDipHint = new QLabel;
    m_presetDipHint->setWordWrap(true);
    m_presetDipHint->setTextFormat(Qt::RichText);
    m_presetDipHint->setTextInteractionFlags(Qt::TextBrowserInteraction);
    m_presetDipHint->setStyleSheet(QStringLiteral("color:#667085;font-weight:400;"));
    connect(m_presetDipHint, &QLabel::linkActivated, this,
            [this](const QString&) { showGuideTopic(QStringLiteral("串口")); });
    presetLeftLayout->addWidget(m_presetDipHint);

    auto presetActions = new QHBoxLayout;
    m_presetFlashBtn = new QPushButton(QStringLiteral("用生成的脚本烧录"));
    m_presetFlashBtn->setObjectName(QStringLiteral("startButton"));
    m_presetFlashBtn->setMinimumHeight(40);
    m_presetSaveBtn = new QPushButton(QStringLiteral("导出脚本…"));
    m_presetSaveBtn->setToolTip(QStringLiteral("导出可直接运行的脚本（已写入笔记本路径）"));
    m_presetImportBtn = new QPushButton(QStringLiteral("导入脚本烧录…"));
    m_presetImportBtn->setToolTip(QStringLiteral("选一个 .lst 直接烧录，不用填参数"));
    presetActions->addWidget(m_presetFlashBtn, 1);
    presetActions->addWidget(m_presetSaveBtn);
    presetActions->addWidget(m_presetImportBtn);
    presetLeftLayout->addLayout(presetActions);
    presetLayout->addWidget(presetLeft);

    auto previewBox = new QGroupBox(QStringLiteral("脚本预览"));
    previewBox->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Expanding);
    auto previewLayout = new QVBoxLayout(previewBox);
    auto previewHead = new QHBoxLayout;
    previewHead->setSpacing(6);
    previewHead->addWidget(new QLabel(QStringLiteral("生成脚本（可手动编辑非路径行）")));
    m_presetEditedLabel = new QLabel;
    m_presetEditedLabel->setStyleSheet(QStringLiteral("color:#b54708;font-weight:600;"));
    previewHead->addWidget(m_presetEditedLabel);
    previewHead->addStretch(1);
    previewLayout->addLayout(previewHead);
    m_presetPreview = new QPlainTextEdit;
    m_presetPreview->setReadOnly(false);
    m_presetPreview->setStyleSheet(
        QStringLiteral("font-family:Consolas,\"Microsoft YaHei UI\",monospace;font-size:13px;"));
    previewLayout->addWidget(m_presetPreview, 1);
    // 预览区手动编辑：标记「*已手动编辑」，烧录/导出用改后的脚本。
    connect(m_presetPreview, &QPlainTextEdit::textChanged, this, [this] {
        if (m_updatingPreview)
            return;
        if (!m_presetEdited) {
            m_presetEdited = true;
            if (m_presetEditedLabel)
                m_presetEditedLabel->setText(QStringLiteral("*已手动编辑"));
        }
    });
    presetLayout->addWidget(previewBox, 1);

    // 参数多时整页滚动：窗口变小也不会把各模块挤在一起。
    auto presetScroll = new QScrollArea;
    presetScroll->setWidgetResizable(true);
    presetScroll->setFrameShape(QFrame::NoFrame);
    presetScroll->setWidget(presetCols);
    presetScroll->setMinimumHeight(320);
    presetTabLayout->addWidget(presetScroll, 1);

    connect(m_presetBox, QOverload<int>::of(&QComboBox::currentIndexChanged),
            this, &MainWindow::onPresetChanged);
    connect(m_presetReloadBtn, &QPushButton::clicked, this, &MainWindow::reloadPresets);
    connect(m_presetFlashBtn, &QPushButton::clicked, this, &MainWindow::flashPreset);
    connect(m_presetSaveBtn, &QPushButton::clicked, this, &MainWindow::savePresetScript);
    connect(m_presetImportBtn, &QPushButton::clicked, this, &MainWindow::importPresetScript);
    connect(presetDocBtn, &QPushButton::clicked, this, [this] {
        showGuideTopic(QStringLiteral("定制脚本"));
    });
    m_tabs->addTab(m_presetTab, QStringLiteral("定制脚本"));

    m_guideTab = new QWidget;
    auto guideLayout = new QHBoxLayout(m_guideTab);
    guideLayout->setContentsMargins(0, 8, 0, 0);
    guideLayout->setSpacing(10);
    m_guideList = new QListWidget;
    m_guideList->setFixedWidth(220);
    // 列表的 sizeHint 高度是“显示全部条目”，不限定会把窗口最小高度撑到 ~680。
    m_guideList->setMinimumHeight(120);
    m_guideList->addItems({
        QStringLiteral("整机烧录"),
        QStringLiteral("启动镜像"),
        QStringLiteral("FAT 写入"),
        QStringLiteral("脚本"),
        QStringLiteral("定制脚本"),
        QStringLiteral("设备树 DTB"),
        QStringLiteral("启动介质"),
        QStringLiteral("并行烧录"),
        QStringLiteral("i.MX 8 / 9"),
        QStringLiteral("读回校验"),
        QStringLiteral("重启设备"),
        QStringLiteral("串口"),
        QStringLiteral("本机 API"),
    });
    m_guideCard = new QGroupBox;
    m_guideCard->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Expanding);
    auto guideCardLayout = new QVBoxLayout(m_guideCard);
    m_guideHow = new QTextEdit;
    m_guideHow->setObjectName(QStringLiteral("guideHow"));
    m_guideHow->setReadOnly(true);
    m_guideHow->setFrameShape(QFrame::NoFrame);
    QFont guideFont = font();
    guideFont.setPixelSize(13);
    guideFont.setWeight(QFont::Normal);
    m_guideHow->setFont(guideFont);
    m_guideHow->document()->setDefaultFont(guideFont);
    m_guideGo = new QPushButton;
    guideCardLayout->addWidget(m_guideHow, 1);
    guideCardLayout->addWidget(m_guideGo, 0, Qt::AlignLeft);
    guideLayout->addWidget(m_guideList);
    guideLayout->addWidget(m_guideCard, 1);
    connect(m_guideList, &QListWidget::currentRowChanged, this, &MainWindow::showGuide);
    connect(m_guideGo, &QPushButton::clicked, this, &MainWindow::openGuideTarget);
    m_guideList->setCurrentRow(0);
    m_tabs->addTab(m_guideTab, QStringLiteral("功能说明"));
    m_tabs->addTab(createReleasePanel(m_tasks, m_tabs, [this] {
        ReleaseRecipe recipe;
        const int index = currentPresetIndex();
        if (index < 0 || index >= m_presets.size() || m_presets.at(index).draft || m_presetEdited) {
            recipe.error = QStringLiteral("请选择已验证的预设。手动编辑的脚本请使用独立配方目录发布。");
            return recipe;
        }
        const auto& preset = m_presets.at(index);
        const auto original = presetValues();
        auto portable = original;
        recipe.media = original.value(QStringLiteral("_target_medium"), currentMedia());
        for (const auto& param : preset.params) {
            if (!ScriptPreset::isFilePath(param) || !ScriptPreset::visible(param, original))
                continue;
            const QString path = original.value(param.name);
            if (path.isEmpty() && !param.editable && !param.required) continue;
            if (path == param.ref && !param.ref.isEmpty()) continue;
            const QFileInfo info(path);
            if (!info.isFile()) {
                recipe.error = QStringLiteral("缺少脚本文件参数：%1").arg(param.description);
                return recipe;
            }
            const QString name = QStringLiteral("assets/%1/%2").arg(recipe.files.size()).arg(info.fileName());
            recipe.files.insert(name, info.absoluteFilePath());
            portable[param.name] = name;
        }
        recipe.script = ScriptPreset::render(preset, portable, true);
        return recipe;
    }), QStringLiteral("内网版本库"));

    m_tabs->addTab(createReleaseApiPanel(m_tabs), QStringLiteral("API 下载"));

    // 串口：板子的 DEBUG UART。uuu 只看得见 USB 阶段，SPL 起不来时原因只在串口上；
    // 板子没进 Fastboot 时 uuu 也发不出命令，得从串口进 U-Boot 控制台。
    auto serialPanel = new QWidget;
    auto serialLayout = new QVBoxLayout(serialPanel);
    serialLayout->setContentsMargins(8, 8, 8, 8);
    serialLayout->setSpacing(8);

    // 板型：串口调试区独立选板子（跨芯片按芯片分组列出全部板型），
    // 调试口与拨码提示按这块板子来；不影响烧录页的目标。
    auto serialBoardRow = new QHBoxLayout;
    serialBoardRow->setSpacing(6);
    serialBoardRow->addWidget(new QLabel(QStringLiteral("板型")));
    m_serialBoardBox = new QComboBox;
    m_serialBoardBox->setMinimumWidth(240);
    m_serialBoardModel = new QStandardItemModel(m_serialBoardBox);
    m_serialBoardBox->setModel(m_serialBoardModel);
    serialBoardRow->addWidget(m_serialBoardBox);
    serialLayout->addLayout(serialBoardRow);
    connect(m_serialBoardBox, &QComboBox::currentIndexChanged, this,
            &MainWindow::onSerialBoardChanged);

    // 调试口与拨码提示跟着「板型」走，紧挨着放，别隔一大截。
    m_serialHint = new QLabel;
    m_serialHint->setWordWrap(true);
    m_serialHint->setTextFormat(Qt::RichText);
    m_serialHint->setTextInteractionFlags(Qt::TextBrowserInteraction);
    connect(m_serialHint, &QLabel::linkActivated, this,
            [this](const QString&) { showGuideTopic(QStringLiteral("串口")); });
    serialLayout->addWidget(m_serialHint);

    auto serialTop = new QHBoxLayout;
    serialTop->setSpacing(6);
    serialTop->addWidget(new QLabel(QStringLiteral("端口")));
    m_serialPortBox = new QComboBox;
    m_serialPortBox->setMinimumWidth(220);
    serialTop->addWidget(m_serialPortBox, 1);
    m_serialRefreshBtn = new QPushButton(QStringLiteral("刷新"));
    m_serialRefreshBtn->setToolTip(QStringLiteral("重新枚举 COM 口（插拔调试线后点一下）"));
    serialTop->addWidget(m_serialRefreshBtn);
    serialTop->addWidget(new QLabel(QStringLiteral("波特率")));
    m_serialBaudBox = new QComboBox;
    m_serialBaudBox->setEditable(true);
    m_serialBaudBox->setMinimumWidth(96);
    m_serialBaudBox->addItems({QStringLiteral("115200"), QStringLiteral("921600"),
                               QStringLiteral("460800"), QStringLiteral("230400"),
                               QStringLiteral("57600"), QStringLiteral("38400"),
                               QStringLiteral("19200"), QStringLiteral("9600"),
                               QStringLiteral("1500000")});
    serialTop->addWidget(m_serialBaudBox);
    m_serialOpenBtn = new QPushButton(QStringLiteral("打开串口"));
    serialTop->addWidget(m_serialOpenBtn);
    m_serialStatus = new QLabel;
    serialTop->addWidget(m_serialStatus);
    serialTop->addStretch(1);
    auto serialClearBtn = new QPushButton(QStringLiteral("清空"));
    auto serialExportBtn = new QPushButton(QStringLiteral("导出"));
    serialTop->addWidget(serialClearBtn);
    serialTop->addWidget(serialExportBtn);
    serialLayout->addLayout(serialTop);

    // 板子状态：从串口输出识别（进了 U-Boot / Linux / 登录界面），直接在页面上显示。
    m_serialStateLabel = new QLabel;
    m_serialStateLabel->setWordWrap(true);
    m_serialStateLabel->setStyleSheet(QStringLiteral("color:#175cd3;font-weight:600;"));
    serialLayout->addWidget(m_serialStateLabel);

    m_serialView = new QPlainTextEdit;
    m_serialView->setReadOnly(true);
    m_serialView->setMinimumHeight(180);
    m_serialView->setMaximumBlockCount(20000);
    m_serialView->setStyleSheet(QStringLiteral(
        "font-family:Consolas,\"Microsoft YaHei UI\",monospace;font-size:13px;"));
    serialLayout->addWidget(m_serialView, 1);

    auto serialSendRow = new QHBoxLayout;
    serialSendRow->setSpacing(6);
    serialSendRow->addWidget(new QLabel(QStringLiteral("发送")));
    m_serialSendEdit = new QLineEdit;
    m_serialSendEdit->setPlaceholderText(
        QStringLiteral("按当前提示符输入 U-Boot 或 Linux 命令"));
    serialSendRow->addWidget(m_serialSendEdit, 1);
    m_serialEndBox = new QComboBox;
    m_serialEndBox->addItems({QStringLiteral("CR"), QStringLiteral("LF"),
                              QStringLiteral("CR+LF"), QStringLiteral("无")});
    serialSendRow->addWidget(m_serialEndBox);
    m_serialSendBtn = new QPushButton(QStringLiteral("发送"));
    serialSendRow->addWidget(m_serialSendBtn);
    serialLayout->addLayout(serialSendRow);

    connect(m_serialRefreshBtn, &QPushButton::clicked, this, &MainWindow::refreshSerialPorts);
    connect(m_serialPortBox, &QComboBox::currentIndexChanged, this, &MainWindow::updateSerialHint);
    connect(m_serialOpenBtn, &QPushButton::clicked, this, &MainWindow::toggleSerial);
    connect(m_serialSendBtn, &QPushButton::clicked, this, &MainWindow::sendSerial);
    connect(m_serialSendEdit, &QLineEdit::returnPressed, this, &MainWindow::sendSerial);
    connect(serialClearBtn, &QPushButton::clicked, m_serialView, &QPlainTextEdit::clear);
    connect(serialExportBtn, &QPushButton::clicked, this, &MainWindow::exportSerial);
    connect(&m_serial, &SerialConsole::received, this, &MainWindow::onSerialReceived);
    connect(&m_serial, &SerialConsole::opened, this, [this](const QString& port, int baud) {
        m_serialStatus->setText(QStringLiteral("已打开 %1 @ %2").arg(port).arg(baud));
        m_serialOpenBtn->setText(QStringLiteral("关闭串口"));
        // 新开一路串口：状态重新识别，别沿用上一次的。
        m_serialBoardState = SerialConsole::BoardState::Unknown;
        m_serialMedium = SerialConsole::BootMedium::Unknown;
        m_serialText.clear();
        updateSerialStateLabel();
        // 波特率填了非标准值时实际按 115200 打开：把框里改回真实值，别让显示和实际不一致。
        m_serialBaudBox->setCurrentText(QString::number(baud));
        m_tasks.config().setSerialPort(port);
        m_tasks.config().setSerialBaud(baud);
    });
    connect(&m_serial, &SerialConsole::closed, this, [this] {
        m_serialStatus->setText(QStringLiteral("已关闭"));
        m_serialOpenBtn->setText(QStringLiteral("打开串口"));
        updateSerialStateLabel();
    });
    connect(&m_serial, &SerialConsole::failed, this, [this](const QString& message) {
        m_serialStatus->setText(QStringLiteral("串口错误"));
        onSerialReceived(QStringLiteral("[串口] %1\n").arg(message));
    });

    const auto addDiagnostic = [this, diagnosticsRow, pageLayout](const QString& title,
                                                                    QWidget* panel) {
        auto toggle = new QToolButton;
        toggle->setText(title);
        toggle->setToolButtonStyle(Qt::ToolButtonTextBesideIcon);
        toggle->setArrowType(Qt::RightArrow);
        toggle->setCheckable(true);
        diagnosticsRow->addWidget(toggle);
        pageLayout->addWidget(panel);
        panel->hide();
        connect(toggle, &QToolButton::toggled, panel, [this, toggle, panel](bool expanded) {
            toggle->setArrowType(expanded ? Qt::DownArrow : Qt::RightArrow);
            panel->setVisible(expanded);
            if (expanded)
                scrollToFlashDiagnostic(panel);
        });
        return FlashDiagnostic{toggle, panel};
    };
    m_serialDiagnostic = addDiagnostic(QStringLiteral("串口调试"), serialPanel);
    connect(m_serialDiagnostic.toggle, &QToolButton::toggled, this, [this](bool on) {
        if (on)
            autoOpenLoginPort();
    });
    m_outputDiagnostic = addDiagnostic(QStringLiteral("命令行输出"), logPanel);
    diagnosticsRow->addStretch(1);

    auto home = new QWidget;
    m_homeTab = home;
    auto homeLayout = new QVBoxLayout(home);
    homeLayout->setContentsMargins(28, 24, 28, 24);
    homeLayout->setSpacing(14);
    auto homeTitle = new QLabel(QStringLiteral("功能选择"));
    homeTitle->setStyleSheet(QStringLiteral("font-size:22px;font-weight:600;color:#101828;"));
    homeLayout->addWidget(homeTitle);
    auto homeHint = new QLabel(QStringLiteral("选择任务后，按照页面提示连接板卡并操作。"));
    homeHint->setWordWrap(true);
    homeLayout->addWidget(homeHint);
    auto choices = new QGridLayout;
    choices->setSpacing(12);
    auto addChoice = [this, choices](int row, int column, const QString& title,
                                    const QString& description, const std::function<void()>& action) {
        auto card = new QGroupBox(title);
        auto box = new QVBoxLayout(card);
        auto text = new QLabel(description);
        text->setWordWrap(true);
        box->addWidget(text);
        auto button = new QPushButton(QStringLiteral("开始"));
        box->addWidget(button);
        choices->addWidget(card, row, column);
        connect(button, &QPushButton::clicked, this, action);
    };
    addChoice(0, 0, QStringLiteral("整机烧录"), QStringLiteral("为板卡安装完整系统。"), [this] {
        m_opBox->setCurrentIndex(m_opBox->findData(QStringLiteral("all")));
        m_tabs->setCurrentWidget(m_flashTab);
    });
    addChoice(0, 1, QStringLiteral("更新启动文件"), QStringLiteral("更新内核、设备树或 FAT 分区里的其他文件。"), [this] {
        m_opBox->setCurrentIndex(m_opBox->findData(QStringLiteral("fat")));
        m_tabs->setCurrentWidget(m_flashTab);
    });
    addChoice(1, 0, QStringLiteral("获取烧录版本"), QStringLiteral("从中心机获取已发布版本，或使用本机版本。"), [this] {
        for (int i = 0; i < m_tabs->count(); ++i)
            if (m_tabs->tabText(i) == QStringLiteral("内网版本库")) { m_tabs->setCurrentIndex(i); break; }
    });
    addChoice(1, 1, QStringLiteral("工程师工具"), QStringLiteral("定制脚本、查看说明和调试。"), [this] {
        m_tabs->setCurrentWidget(m_presetTab);
    });
    homeLayout->addLayout(choices);
    homeLayout->addStretch();
    m_tabs->insertTab(0, home, QStringLiteral("首页"));
    m_tabs->setCurrentWidget(home);

    root->addWidget(m_tabs, 1);
}

void MainWindow::scrollToFlashDiagnostic(QWidget* panel)
{
    // 展开后等滚动区重新计算内容高度，再定位到调试区开头。
    QTimer::singleShot(0, m_flashScroll, [scroll = m_flashScroll, panel] {
        if (panel->isVisible())
            scroll->verticalScrollBar()->setValue(panel->y());
    });
}

void MainWindow::openFlashDiagnostic(const FlashDiagnostic& diagnostic)
{
    m_tabs->setCurrentWidget(m_flashTab);
    if (diagnostic.toggle->isChecked())
        scrollToFlashDiagnostic(diagnostic.panel);
    else
        diagnostic.toggle->setChecked(true);
}

void MainWindow::showGuide(int index)
{
    struct Item {
        const char* title;
        const char* how;
        int target;
        const char* go;
    };
    const Item items[] = {
        {"整卡烧录",
         "适用\n"
         "SD、eMMC、NVMe。写入启动文件与系统镜像，覆盖目标介质。\n\n"
         "前提\n"
         "设备处于串行下载（SDPS 或 SDP），且已选择镜像包。\n整批共用同一份启动文件与镜像；一批出现多种芯片时会提示，默认不继续。\n\n"
         "操作\n"
         "1. 拨码置于串行下载，USB 接下载口，上电。\n"
         "2. 在「烧录」选择板型与介质。介质与拨码一致。\n"
         "3. 用「启动文件」「系统镜像」右侧「更换…」指定文件。\n"
         "4. 执行「开始整卡烧录」。烧录中可「取消」。\n"
         "5. 设备每 5 秒自动检测，也可执行「检测设备」。\n"
         "6. 完成后断电，拨码切回目标介质并上电。串口进入系统后勾选确认。",
         0, "打开烧录"},
        {"启动镜像",
         "适用\n"
         "NXP Linux BSP 压缩包。按当前板型提取启动文件与系统镜像，并核对版本。\n\n"
         "操作\n"
         "1. 先选择板型。\n"
         "2. 用「启动文件」「系统镜像」右侧「更换…」指定文件。\n"
         "3. 「启动文件」「系统镜像」显示文件名，下方显示版本。\n"
         "4. 版本不一致时禁止烧录，重新选择同一压缩包。\n\n"
         "替换单个文件使用对应行的「更换…」。",
         0, "打开烧录"},
        {"FAT 写入",
         "适用\n"
         "SD、eMMC 上已有的 FAT 分区，仅根目录。\n\n"
         "前提\n"
         "设备停在 Fastboot。整卡烧录结束且未断电时即处于该状态。\n\n"
         "操作\n"
         "1. 在「烧录」页的「FAT 写入」里，单分区直接拖入文件。\n"
         "2. 多分区时先选择分区，再拖入或「选择文件写入…」。",
         0, "打开烧录"},
        {"脚本",
         "默认\n"
         "芯片配置文件 [script] 按「目标介质」给：SD = sd_all，eMMC = emmc_all，\n"
         "NVMe = nvme_all，NAND = nand，QSPI NOR = qspi，SPI NAND = spi_nand。\n\n"
         "覆盖\n"
         "「脚本」下拉可改成该芯片的其它内置脚本，或「上传自定义脚本…」选一个 .lst；\n"
         "自定义 .lst 优先级最高。\n\n"
         "自己写脚本\n"
         "第一行 uuu_version，随后 # @名字 | 说明 声明参数，其余每行「协议: 命令 参数」。\n"
         "先看现成的：点「查看脚本…」看内置脚本，数据目录 scripts/ 下有例子。\n"
         "菜单「脚本写法说明」有完整写法与常见错误。\n\n"
         "操作\n"
         "常规流程不用改；特殊流程（如 NAND 整包 UBI）才在「脚本」行改。",
         0, "打开烧录"},
        {"定制脚本",
         "用途\n"
         "按脚本模板烧录：选预设 → 填参数 → 生成脚本 → 直接烧录。\n\n"
         "面板怎么用\n"
         "1. 「预设」下拉选一个模板（按分组：整卡烧录 / 单分区更新 / 示例模板）。\n"
         "2. 每行一个参数，标签是中文说明，必填的带红色 *。\n"
         "3. 文件参数点「选择…」选文件，也可直接输路径；\n"
         "   灰框是固定值，勾「解锁修改」才能改；\n"
         "   下拉框可选，随上面的选择自动显隐。\n"
         "4. 右侧预览是生成的脚本，可手动编辑非路径行；\n"
         "   标题旁出现「*已手动编辑」后，烧录 / 导出用改后的脚本。\n\n"
         "参数说明\n"
         "· 引导镜像文件：imx-boot / flash.bin，启动用的引导镜像。\n"
         "· 系统整卡镜像：.wic / .wic.zst / .wic.bz2，整卡系统镜像。\n"
         "· eMMC 控制器总线号：i.MX95/93 eMMC=0、SD=1；i.MX8MP eMMC=2。\n"
         "· eMMC Boot ACK 配置位：一般填 0。\n"
         "· 目标介质：整卡烧录选 eMMC 或 SD 卡，须与拨码一致。\n"
         "· 启动分区号：内核 / DTB 所在的 FAT32 分区，Yocto 默认第 1 分区。\n"
         "· 目标设备树 / 本地 DTB 文件：见「设备树 DTB」条目。\n\n"
         "设备树（DTB）\n"
         "「DTB 生效方式」两种：\n"
         "· 修改 U-Boot 环境变量（默认）：把 fdtfile 改成镜像里已有的 DTB 名，\n"
         "  不用准备文件，最常用。\n"
         "· 写入外部 DTB 文件：你有新的 DTB 时，写进启动分区 FAT 再设 fdtfile；\n"
         "  需要在「本地 DTB 文件」选一个 .dtb。\n"
         "选「修改 U-Boot 环境变量」后，下方才出现「目标设备树」下拉，挑对应板型的那个。\n\n"
         "导出 / 导入\n"
         "· 「导出脚本…」把生成的脚本存成文件，路径已写死，可直接 uuu -b 脚本.lst 跑。\n"
         "· 「导入脚本烧录…」选一个 .lst 直接烧录，不用填表单。\n\n"
         "手动命令\n"
         "在「烧录」底部展开「命令行输出」，即可看到「手动命令」输入框。设备停在 Fastboot 时，\n"
         "可手动发一条 U-Boot 命令（如 saveenv / env default -a / mmc dev 0）。\n"
         "自动烧录失败时也能用它手动补救；失败原因会自动分析并写进日志。\n\n"
         "操作\n"
         "1. 「用生成的脚本烧录」直接烧；或「导出脚本…」导出给客户。\n"
         "2. 参数没填会提示；必填带 * 。",
         1, "打开定制脚本"},
        {"设备树 DTB",
         "何时需要\n"
         "一份 BSP 镜像里带多个板子的 DTB。烧完整卡后，板子的 U-Boot 要知道用哪个\n"
         "设备树文件启动内核，靠环境变量 fdtfile 指定。本程序在\n"
         "「定制脚本」页选好后跟着写入。\n\n"
         "修改 U-Boot 环境变量（默认）\n"
         "只把 fdtfile 改成镜像里已有的 DTB 名（setenv fdtfile xxx.dtb + saveenv）。\n"
         "镜像里自带这些 DTB，不用你准备文件，最常用。\n\n"
         "写入外部 DTB 文件\n"
         "你自己有新的 DTB，就把它写进启动分区的 FAT（fatwrite）再设 fdtfile。\n"
         "需要在「定制脚本」页「本地 DTB 文件」选一个 .dtb。\n\n"
         "怎么选\n"
         "先在「DTB 生效方式」里选一种：选「修改 U-Boot 环境变量」时，下方才出现「目标设备树」下拉，挑镜像里对应板型的那个。\n\n"
         "各选项含义（以 i.MX95 为例）\n"
         "· imx95-19x19-evk.dtb：基础板，什么都不插（默认，最常用）。\n"
         "· imx95-19x19-evk-adv7535.dtb：插了 ADV7535 子卡（MIPI DSI 转 HDMI 输出）。\n"
         "· imx95-19x19-evk-boe-wxga-lvds-panel.dtb：接了 BOE WXGA LVDS 液晶屏。\n"
         "· imx95-19x19-evk-ap1302.dtb：接了 AP1302 摄像头（MIPI CSI）。\n"
         "选错外设对应的 DTB 就不工作。i.MX93 / i.MX8M 同理（基础板 / LVDS 屏 / 摄像头 / 不同板型）。\n\n"
         "操作\n"
         "在「定制脚本」页的参数区设；不懂就点该页的「说明」按钮。",
         1, "打开定制脚本"},
        {"启动介质",
         "可选\n"
         "SD 卡、eMMC、NAND、QSPI NOR、SPI NAND、NVMe。须与启动拨码一致。\n\n"
         "写入范围\n"
         "SD、eMMC、NVMe：整卡烧录，需要系统镜像。\n"
         "NAND、QSPI NOR、SPI NAND：仅写入启动文件。",
         0, "打开烧录"},
        {"并行烧录",
         "范围\n"
         "当前所有处于串行下载、且芯片已有配置的设备。\n\n"
         "行为\n"
         "一次提交，全部写入同一镜像。已有任务进行时拒绝新的一批。\n\n"
         "操作\n"
         "各板进入串行下载后，执行一次开始。烧录过程中保持 USB 连接与供电。",
         0, "打开烧录"},
        {"i.MX 8 / 9",
         "范围\n"
         "已提供配置文件的 i.MX 8 与 i.MX 9。\n\n"
         "行为\n"
         "按 uuu 识别的芯片加载配置，板型列表切换为该芯片。\n"
         "未匹配配置时，状态栏给出芯片名并禁止烧录。\n\n"
         "操作\n"
         "板型与封装、内存一致。",
         0, "打开烧录"},
        {"读回校验",
         "适用\n"
         "SD、eMMC、NVMe（比整卡 wic）；QSPI（比启动文件）。设备停在 Fastboot。\n\n"
         "行为\n"
         "从存储读回，与文件逐段比对 CRC32。SD / eMMC 跳过前 8MB 启动区（启动文件覆盖过）。\n"
         "NAND、SPI NAND 无此操作（布局不是原样写）。\n\n"
         "操作\n"
         "在「烧录」页的「烧录任务」里执行「读回校验（CRC）」。",
         0, "打开烧录"},
        {"重启设备",
         "适用\n"
         "设备停在 Fastboot。整卡烧录结束且未断电时即处于该状态。\n\n"
         "行为\n"
         "向设备发送重启，由拨码决定下次启动介质。\n\n"
         "操作\n"
         "在「烧录」页的「烧录任务」里执行「重启设备」。",
         0, "打开烧录"},
        {"串口",
         "用途\n"
         "看板子的 DEBUG UART：启动日志、U-Boot 提示、内核报错。\n\n"
         "为什么需要\n"
         "uuu 只看得见 USB 阶段。SDPS 下载到 100% 后设备没重新枚举时，原因只打在\n"
         "串口上；设备没进 Fastboot 时 uuu 也发不出命令。\n\n"
         "操作\n"
         "1. 调试 USB 线插到板子的 DEBUG UART 口，装好驱动后在设备管理器看 COM 号。\n"
         "2. 在「烧录」底部展开「串口调试」。点「刷新」列出 COM 口，选中调试口，波特率 115200，点「打开串口」。\n"
         "3. 上电看启动日志；要进 U-Boot 时在倒计时结束前按 Ctrl+C，\n"
         "   然后在「发送」里输入 mmc list / mmc info / env info / mmc erase 等命令。\n"
         "4. 日志可「导出」，下次打开会带出上次的端口与波特率。",
         2, "打开串口"},
        {"本机 API",
         "监听\n"
         "127.0.0.1，仅本机。\n\n"
         "接口\n"
         "GET  /v1/health\n"
         "GET  /v1/devices\n"
         "GET  /v1/tasks\n"
         "GET  /v1/tasks/<id>\n"
         "POST /v1/detect\n"
         "POST /v1/flash     bootloader, image, media\n"
         "POST /v1/cancel",
         -1, ""},
    };
    const int count = int(sizeof(items) / sizeof(items[0]));
    if (index < 0 || index >= count || !m_guideCard)
        return;
    const Item& item = items[index];
    m_guideCard->setTitle(QString::fromUtf8(item.title));
    QString how = QString::fromUtf8(item.how);
    if (QString::fromUtf8(item.title) == QStringLiteral("本机 API")) {
        const bool on = m_api && m_api->port() != 0;
        how += on
            ? QStringLiteral("\n\n现在的地址：http://127.0.0.1:%1").arg(m_api->port())
            : QStringLiteral("\n\n这次启动没有打开接口。");
    }
    if (QString::fromUtf8(item.title) == QStringLiteral("串口")) {
        const QString dip = serialDipGuide(activeBoard());
        if (!dip.isEmpty())
            how += QStringLiteral("\n\n串口没输出\n%1").arg(dip);
    }
    m_guideHow->setPlainText(how);
    m_guideTarget = item.target;
    m_guideGo->setVisible(item.target >= 0);
    if (item.target >= 0)
        m_guideGo->setText(QString::fromUtf8(item.go));
}

// 跳到「功能说明」的某个条目（按标题名找）。
void MainWindow::showGuideTopic(const QString& title)
{
    if (!m_guideList || !m_tabs || !m_guideTab)
        return;
    for (int i = 0; i < m_guideList->count(); ++i) {
        if (m_guideList->item(i)->text() == title) {
            m_guideList->setCurrentRow(i);
            break;
        }
    }
    m_tabs->setCurrentWidget(m_guideTab);
}

void MainWindow::openGuideTarget()
{
    // 串口条目跳到「烧录」页里的串口调试区。
    const QString topic = m_guideList && m_guideList->currentItem()
        ? m_guideList->currentItem()->text() : QString();
    if (topic == QStringLiteral("串口")) {
        openFlashDiagnostic(m_serialDiagnostic);
        return;
    }
    if ((topic == QStringLiteral("设备树 DTB") || topic == QStringLiteral("定制脚本"))
        && m_presetTab) {
        m_tabs->setCurrentWidget(m_presetTab);
        return;
    }
    if (m_flashTab)
        m_tabs->setCurrentWidget(m_flashTab);
}

void MainWindow::loadSettings()
{
    AppConfig& config = m_tasks.config();
    m_bootEdit->setText(config.bootloaderPath());
    m_linuxEdit->setText(config.linuxImagePath());
    if (m_autoVerify)
        m_autoVerify->setChecked(config.verifyAfterFlash());
    // 串口：带出上次用的端口与波特率；波特率不是常用值时落回 115200（填错只会收到乱码）。
    if (m_serialBaudBox) {
        const int saved = SerialConsole::isStandardBaud(config.serialBaud())
            ? config.serialBaud() : 115200;
        const QString baud = QString::number(saved);
        const int at = m_serialBaudBox->findText(baud);
        if (at >= 0)
            m_serialBaudBox->setCurrentIndex(at);
        else
            m_serialBaudBox->setEditText(baud);
    }
    refreshSerialPorts();
    refreshSerialBoards();
}

void MainWindow::saveFiles()
{
    AppConfig& config = m_tasks.config();
    config.setBootloaderPath(m_bootEdit->text());
    config.setLinuxImagePath(m_linuxEdit->text());
    const QString bootDir = QFileInfo(m_bootEdit->text()).absolutePath();
    const QString linuxDir = QFileInfo(m_linuxEdit->text()).absolutePath();
    if (!m_bootEdit->text().isEmpty() && QFileInfo::exists(bootDir))
        config.setLastDir(bootDir);
    if (!m_linuxEdit->text().isEmpty() && QFileInfo::exists(linuxDir))
        config.setLastDir(linuxDir);
}

void MainWindow::detect()
{
    m_holdResult = false;
    m_tasks.detect();
}

// 一批里出现多种芯片时提示：整批共用同一份 Bootloader 与镜像，可能烧错。
bool MainWindow::confirmMixedChips()
{
    QStringList chips;
    for (const DeviceInfo& device : m_tasks.devices()) {
        if (!m_tasks.isFlashTarget(device))
            continue;
        if (!device.chip.isEmpty() && !chips.contains(device.chip))
            chips << device.chip;
    }
    if (chips.size() < 2)
        return true;
    const auto answer = QMessageBox::warning(
        this, QStringLiteral("芯片不一致"),
        QStringLiteral("检测到 %1 种可烧录芯片（%2），"
                       "但整批共用同一份 Bootloader 与镜像，继续可能把镜像烧到不匹配的芯片上。\n\n"
                       "确认要继续吗？")
            .arg(chips.size())
            .arg(chips.join(QStringLiteral("、"))),
        QMessageBox::Yes | QMessageBox::No, QMessageBox::No);
    return answer == QMessageBox::Yes;
}

// 当前选中的烧录方式：all（整卡烧录）/ fat（分区烧录，写 FAT 分区文件）。
QString MainWindow::currentOp() const
{
    return m_opBox ? m_opBox->currentData().toString() : QStringLiteral("all");
}

// 「进入 Bootloader」：uuu -b spl，只把 Bootloader 送进内存并进 Fastboot，不写存储。
void MainWindow::enterBootloader()
{
    if (m_bootEdit->text().isEmpty() || !QFileInfo::exists(m_bootEdit->text())) {
        QMessageBox::warning(this, QStringLiteral("缺少启动文件"),
                             QStringLiteral("请先选择启动文件（imx-boot-*），再进入 Bootloader。"));
        return;
    }
    FlashRequest request;
    request.bootloaderPath = m_bootEdit->text();
    request.media = currentMedia();
    m_utilityResult->clear();
    m_holdResult = false;
    m_tasks.enterBootloader(request);
}

void MainWindow::startFlash()
{
    // 分区烧录：走 FAT 文件写入（要求板子停在 Fastboot）。
    if (currentOp() == QStringLiteral("fat")) {
        onFatConfirm();
        return;
    }
    if (!confirmMixedChips())
        return;
    // 引导镜像 / 整卡镜像填反了：uuu 只会报「等待 Fastboot 超时」，这里直接拦下来。
    const QString swapped = swappedFilesWarning(m_bootEdit->text(), m_linuxEdit->text());
    if (!swapped.isEmpty()) {
        QMessageBox::warning(this, QStringLiteral("文件可能填反了"), swapped);
        return;
    }
    FlashRequest request;
    request.bootloaderPath = m_bootEdit->text();
    request.linuxImagePath = m_linuxEdit->text();
    request.boardName = activeBoard().name;
    request.media = m_mediaBox ? m_mediaBox->currentData().toString()
                              : QStringLiteral("sd");
    request.scriptName = m_customScriptPath.isEmpty() ? m_scriptChoice : QString();
    request.scriptPath = m_customScriptPath;
    request.target = mediaDisplayName(request.media);
    m_log->clear();
    m_utilityResult->clear();
    m_holdResult = false;
    const QStringList ids = m_tasks.submit(request);
    if (ids.isEmpty())
        m_log->appendPlainText(m_tasks.submitError());
}

QString MainWindow::currentMedia() const
{
    return m_mediaBox ? m_mediaBox->currentData().toString() : QStringLiteral("sd");
}

// 「读回校验（CRC）」：整卡烧录的比 wic，QSPI 比启动文件；要求板子停在 Fastboot。
void MainWindow::startVerify()
{
    const QString media = currentMedia();
    if (!mediaSupportsCrcVerify(media))
        return;
    const QString target = mediaVerifyUsesImage(media) ? m_linuxEdit->text()
                                                      : m_bootEdit->text();
    if (target.isEmpty() || !QFileInfo::exists(target))
        return;
    FlashRequest request;
    request.bootloaderPath = m_bootEdit->text();
    request.linuxImagePath = m_linuxEdit->text();
    request.media = media;
    m_utilityResult->clear();
    m_tasks.verifyCrc(request);
}

// 整批烧录成功后，按勾选自动读回校验。
void MainWindow::maybeAutoVerify()
{
    if (!m_autoVerify || !m_autoVerify->isChecked())
        return;
    if (m_task.state != TaskState::Succeeded)
        return;
    startVerify();
}

// ---- 定制脚本 ----

// 本机 uuu 路径：配置覆盖 → 程序目录 → PATH（与 UUUAdapter 的查找顺序一致）。
static QString findUuuExe(const QString& override)
{
    if (!override.isEmpty() && QFileInfo::exists(override))
        return QFileInfo(override).absoluteFilePath();
#if defined(Q_OS_WIN)
    const QString name = QStringLiteral("uuu.exe");
#else
    const QString name = QStringLiteral("uuu");
#endif
    const QString local = QDir(QCoreApplication::applicationDirPath()).filePath(name);
    if (QFileInfo::exists(local))
        return local;
    return QStandardPaths::findExecutable(name);
}

// 文件对话框起始目录：当前值所在目录 → 「下载」→ 上次目录 → 主目录。
QString MainWindow::browseStartDir(const QString& current)
{
    if (!current.isEmpty()) {
        const QString dir = QFileInfo(current).absolutePath();
        if (QFileInfo::exists(dir))
            return dir;
    }
    const QString downloads = QStandardPaths::writableLocation(QStandardPaths::DownloadLocation);
    if (!downloads.isEmpty() && QFileInfo::exists(downloads))
        return downloads;
    const QString last = m_tasks.config().lastDir();
    if (!last.isEmpty() && QFileInfo::exists(last))
        return last;
    return QDir::homePath();
}

// 预设下拉当前选中的预设下标：下拉里有分组标题行，
// 不能直接用 currentIndex()（那是行号）。
int MainWindow::currentPresetIndex() const
{
    if (!m_presetBox)
        return -1;
    const QVariant data = m_presetBox->currentData();
    return data.isValid() ? data.toInt() : -1;
}

// 预设目录：数据目录 presets/，客户自己丢 .uuu / .lst 进去。
QString MainWindow::presetDir() const
{
    const QString dir = QDir(m_tasks.storageDir()).filePath(QStringLiteral("presets"));
    QDir().mkpath(dir);
    return dir;
}

// 刷新预设：只列 presets/ 目录下的 *.uuu / *.lst（数据目录 + exe 同目录）。
void MainWindow::reloadPresets()
{
    if (!m_presetBox)
        return;
    QVector<ScriptPreset::Preset> presets;
    QStringList seen;   // 已收录的 id，去重用
    // 数据目录 + 随程序打包的示例（exe 同目录 presets/）。
    QStringList dirs{presetDir()};
    const QString shipped = QDir(QCoreApplication::applicationDirPath()).filePath(QStringLiteral("presets"));
    // 两个目录其实是同一个时（默认都在程序目录）只扫一次，否则同名脚本会重复列出。
    if (QDir(shipped).exists()
        && QFileInfo(shipped).canonicalFilePath() != QFileInfo(presetDir()).canonicalFilePath())
        dirs << shipped;
    for (const QString& dir : dirs) {
        const QVector<ScriptPreset::Preset> found = ScriptPreset::loadDir(dir);
        for (const ScriptPreset::Preset& preset : found) {
            // 同名（同 id）只保留先扫到的那个：数据目录优先。
            if (seen.contains(preset.id))
                continue;
            seen.push_back(preset.id);
            presets.push_back(preset);
        }
    }
    m_presets = presets;

    const QSignalBlocker blocker(m_presetBox);
    m_presetModel->clear();
    // 按 `# @group` 分组：每组一行灰色标题（不可选），下面列该组预设。
    QStringList groups;
    for (const ScriptPreset::Preset& preset : m_presets) {
        const QString group = preset.group.isEmpty()
            ? QStringLiteral("其它") : preset.group;
        if (!groups.contains(group))
            groups.push_back(group);
    }
    int firstPresetRow = -1;
    for (const QString& group : groups) {
        auto* header = new QStandardItem(group);
        header->setFlags(Qt::NoItemFlags);
        header->setForeground(QBrush(QColor(QStringLiteral("#667085"))));
        QFont headerFont = font();
        headerFont.setBold(true);
        header->setFont(headerFont);
        m_presetModel->appendRow(header);
        for (int i = 0; i < m_presets.size(); ++i) {
            const ScriptPreset::Preset& preset = m_presets.at(i);
            const QString g = preset.group.isEmpty()
                ? QStringLiteral("其它") : preset.group;
            if (g != group)
                continue;
            // `# @draft`：未真机验证的模板，标题标注「需验证」。
            const QString title = preset.draft
                ? preset.title + QStringLiteral("（需验证）") : preset.title;
            auto* item = new QStandardItem(title);
            item->setData(i, Qt::UserRole);
            m_presetModel->appendRow(item);
            if (firstPresetRow < 0)
                firstPresetRow = item->row();
        }
    }
    if (firstPresetRow >= 0)
        m_presetBox->setCurrentIndex(firstPresetRow);
    onPresetChanged(currentPresetIndex());
}

void MainWindow::onPresetChanged(int index)
{
    Q_UNUSED(index);
    m_presetEdited = false;
    if (m_presetEditedLabel)
        m_presetEditedLabel->clear();
    updatePresetDipHint();
    rebuildPresetParams();
    updatePresetPreview();
}

// 参数标签：用 `|` 后面的中文说明（面向用户，不显示脚本里的占位符名），
// 必填项加红色 `*`；鼠标悬停显示完整说明。
static QLabel* presetParamLabel(const ScriptPreset::Param& param)
{
    const QString desc = param.description.isEmpty() ? param.name : param.description;
    QString text = QStringLiteral("<span>%1</span>").arg(desc.toHtmlEscaped());
    if (param.required)
        text += QStringLiteral(" <span style=\"color:#b42318;\">*</span>");
    auto* label = new QLabel;
    label->setTextFormat(Qt::RichText);
    label->setText(text);
    label->setToolTip(ScriptPreset::paramSummary(param));
    return label;
}

// 参数表：有默认值 → 灰显只读；无默认值 → 可填 + 「选择…」。
void MainWindow::rebuildPresetParams()
{
    if (!m_presetParamForm)
        return;
    while (m_presetParamForm->rowCount() > 0)
        m_presetParamForm->removeRow(0);
    m_presetEdits.clear();
    m_presetCombos.clear();
    m_presetFields.clear();

    const int index = m_presetBox ? currentPresetIndex() : -1;
    if (index < 0 || index >= m_presets.size())
        return;
    const ScriptPreset::Preset& preset = m_presets.at(index);
    // 上次填过的值（按预设记忆）：自动带出，省得每次重选 loader / wic。
    const QMap<QString, QString> saved = m_tasks.config().presetValues(preset.id);

    for (const ScriptPreset::Param& param : preset.params) {
        // 标签用中文说明（必填加 `*`）。
        auto* label = presetParamLabel(param);
        // 下拉枚举 / 方式选择：QComboBox，值写进脚本。
        if (ScriptPreset::isChoice(param)) {
            auto* combo = new QComboBox;
            combo->setToolTip(ScriptPreset::paramSummary(param));
            for (const ScriptPreset::Option& opt : param.options)
                combo->addItem(opt.label.isEmpty() ? opt.value : opt.label, opt.value);
            // 设备树下拉：板型配置里记了本板默认 DTB（b*.dtb）时，排到最前并默认选中，
            // 免得选了 FRDM 板却默认成 EVK 的 DTB。用 SoC 前缀（imx8mp / imx93 …）
            // 判断该 DTB 属不属于当前预设，避免把别的芯片的 DTB 塞进来。
            const BoardProfile board = activeBoard();
            bool isDtb = !param.options.isEmpty();
            for (const ScriptPreset::Option& opt : param.options) {
                if (!opt.value.endsWith(QStringLiteral(".dtb"))) {
                    isDtb = false;
                    break;
                }
            }
            const auto socToken = [](const QString& dtb) {
                const int dash = dtb.indexOf(QLatin1Char('-'));
                return dash > 0 ? dtb.left(dash) : dtb;
            };
            const bool boardDtbFits = isDtb && !board.dtb.isEmpty()
                && !param.options.isEmpty()
                && socToken(board.dtb) == socToken(param.options.first().value);
            if (boardDtbFits) {
                const int at = combo->findData(board.dtb);
                if (at >= 0)
                    combo->removeItem(at);
                combo->insertItem(0, QStringLiteral("%1（本板）").arg(board.dtb), board.dtb);
            }

            // 选中优先级：本板默认 DTB > 上次记忆 > 预设里的默认值。
            // 本板默认放最前，免得选了 FRDM 板却因上次记忆落回 EVK 的 DTB。
            int want = -1;
            if (param.hasDefault && !param.value.isEmpty())
                want = combo->findData(param.value);
            if (saved.contains(param.name)) {
                const int at = combo->findData(saved.value(param.name));
                if (at >= 0)
                    want = at;
            }
            if (boardDtbFits) {
                const int at = combo->findData(board.dtb);
                if (at >= 0)
                    want = at;
            }
            if (want >= 0)
                combo->setCurrentIndex(want);
            connect(combo, QOverload<int>::of(&QComboBox::currentIndexChanged),
                    this, [this] { onPresetFormChanged(); updateUi(); });
            m_presetParamForm->addRow(label, combo);
            m_presetEdits.push_back(nullptr);
            m_presetCombos.push_back(combo);
            m_presetFields.push_back(combo);
            continue;
        }
        auto* edit = new QLineEdit;
        // 输入框提示面向用户：文件参数提示「请选择文件」，不显示脚本占位符名。
        edit->setPlaceholderText(ScriptPreset::isFilePath(param)
            ? QStringLiteral("请选择文件") : QStringLiteral("请输入"));
        edit->setToolTip(ScriptPreset::paramSummary(param));
        // 预设记忆：上次填过的文件路径自动带出；这个预设还没填过时，
        // 用烧录页最近一次用的路径兜底（按名字/说明判断是引导还是整卡镜像）。
        if (saved.contains(param.name)) {
            edit->setText(saved.value(param.name));
        } else if (ScriptPreset::isFilePath(param) && param.value.isEmpty()) {
            const QString key =
                (param.name + QLatin1Char(' ') + param.description).toLower();
            const bool boot = key.contains(QStringLiteral("boot"))
                || key.contains(QStringLiteral("引导")) || key.contains(QStringLiteral("flash"));
            const bool image = key.contains(QStringLiteral("image"))
                || key.contains(QStringLiteral("整卡")) || key.contains(QStringLiteral("系统"));
            const AppConfig& cfg = m_tasks.config();
            if (boot && !image)
                edit->setText(cfg.bootloaderPath());
            else if (image && !boot)
                edit->setText(cfg.linuxImagePath());
        }
        // `kind: const`：灰显只读，勾选「解锁修改」后可编辑。
        if (param.kind == ScriptPreset::Kind::Const) {
            edit->setText(saved.value(param.name, param.value));
            edit->setReadOnly(true);
            edit->setEnabled(false);
            auto* row = new QWidget;
            auto* rowLayout = new QHBoxLayout(row);
            rowLayout->setContentsMargins(0, 0, 0, 0);
            rowLayout->setSpacing(6);
            rowLayout->addWidget(edit, 1);
            auto* unlock = new QCheckBox(QStringLiteral("解锁修改"));
            rowLayout->addWidget(unlock);
            connect(unlock, &QCheckBox::toggled, this, [edit](bool on) {
                edit->setReadOnly(!on);
                edit->setEnabled(on);
            });
            connect(edit, &QLineEdit::textChanged, this, [this] {
                onPresetFormChanged();
                updateUi();
            });
            m_presetParamForm->addRow(label, row);
            m_presetEdits.push_back(edit);
            m_presetCombos.push_back(nullptr);
            m_presetFields.push_back(row);
            continue;
        }
        if (!param.editable) {
            edit->setText(saved.value(param.name, param.value));
            edit->setReadOnly(true);
            edit->setEnabled(false);
            m_presetParamForm->addRow(label, edit);
            m_presetEdits.push_back(edit);
            m_presetCombos.push_back(nullptr);
            m_presetFields.push_back(edit);
            continue;
        }
        auto* row = new QWidget;
        auto* rowLayout = new QHBoxLayout(row);
        rowLayout->setContentsMargins(0, 0, 0, 0);
        rowLayout->setSpacing(6);
        rowLayout->addWidget(edit, 1);
        auto* browse = new QPushButton(QStringLiteral("选择…"));
        browse->setToolTip(QStringLiteral("选择文件（也可直接输入路径）"));
        rowLayout->addWidget(browse);
        connect(browse, &QPushButton::clicked, this, [this, edit] {
            const QString path = QFileDialog::getOpenFileName(
                this, QStringLiteral("选择要烧录的文件"), browseStartDir(edit->text()),
                QStringLiteral("镜像文件 (*.bin *.wic *.wic.zst *.wic.bz2 *.img *.dtb *.ext4"
                               " *.zst *.bz2 *.zip *.tar *.gz);;所有文件 (*)"));
            if (path.isEmpty())
                return;
            edit->setText(path);
            m_tasks.config().setLastDir(QFileInfo(path).absolutePath());
        });
        connect(edit, &QLineEdit::textChanged, this, [this] {
            onPresetFormChanged();
            updateUi();
        });
        m_presetParamForm->addRow(label, row);
        m_presetEdits.push_back(edit);
        m_presetCombos.push_back(nullptr);
        m_presetFields.push_back(row);
    }
    if (preset.params.isEmpty()) {
        auto* none = new QLabel(QStringLiteral("该脚本没有参数，直接烧录。"));
        none->setStyleSheet(QStringLiteral("color:#667085;font-weight:400;"));
        m_presetParamForm->addRow(none);
    }
}

// 单个参数当前取值：下拉取选中项，固定参数取默认值，可选参数取输入框。
QString MainWindow::presetParamText(int index) const
{
    const int presetIndex = m_presetBox ? currentPresetIndex() : -1;
    if (presetIndex < 0 || presetIndex >= m_presets.size())
        return QString();
    const ScriptPreset::Preset& preset = m_presets.at(presetIndex);
    if (index < 0 || index >= preset.params.size())
        return QString();
    const ScriptPreset::Param& param = preset.params.at(index);
    if (ScriptPreset::isChoice(param)) {
        if (index < m_presetCombos.size() && m_presetCombos.at(index))
            return m_presetCombos.at(index)->currentData().toString();
        return param.value;
    }
    // 常量灰显时取默认值；解锁修改后取输入框内容。
    if (param.kind == ScriptPreset::Kind::Const) {
        if (index < m_presetEdits.size() && m_presetEdits.at(index))
            return m_presetEdits.at(index)->text().trimmed();
        return param.value;
    }
    if (!param.editable)
        return param.value;
    const QString text = index < m_presetEdits.size() && m_presetEdits.at(index)
        ? m_presetEdits.at(index)->text().trimmed() : QString();
    return text.isEmpty() ? param.value : text;
}

// 单个参数当前是否显示：只在 `@if` 分支里出现的参数，随 @mode 切换显隐。
bool MainWindow::presetParamVisible(int index) const
{
    const int presetIndex = m_presetBox ? currentPresetIndex() : -1;
    if (presetIndex < 0 || presetIndex >= m_presets.size())
        return true;
    const ScriptPreset::Preset& preset = m_presets.at(presetIndex);
    if (index < 0 || index >= preset.params.size())
        return true;
    return ScriptPreset::visible(preset.params.at(index), presetValues());
}

// 按当前参数值刷新每行的显隐。
void MainWindow::updatePresetParamVisibility()
{
    if (!m_presetParamForm)
        return;
    const int presetIndex = m_presetBox ? currentPresetIndex() : -1;
    if (presetIndex < 0 || presetIndex >= m_presets.size())
        return;
    const ScriptPreset::Preset& preset = m_presets.at(presetIndex);
    const QMap<QString, QString> values = presetValues();
    for (int i = 0; i < preset.params.size() && i < m_presetFields.size(); ++i) {
        QWidget* field = m_presetFields.at(i);
        if (!field)
            continue;
        m_presetParamForm->setRowVisible(field,
            ScriptPreset::visible(preset.params.at(i), values));
    }
}

// 收集当前参数值：下拉取选中项，可选参数取输入框，固定参数取默认值。
QMap<QString, QString> MainWindow::presetValues() const
{
    QMap<QString, QString> values;
    const int index = m_presetBox ? currentPresetIndex() : -1;
    if (index < 0 || index >= m_presets.size())
        return values;
    const ScriptPreset::Preset& preset = m_presets.at(index);
    for (int i = 0; i < preset.params.size(); ++i)
        values.insert(preset.params.at(i).name, presetParamText(i));
    return values;
}

// 右侧预览：把用户填的值回填进脚本；下面给一行实际会跑的 uuu 命令。
void MainWindow::updatePresetPreview()
{
    if (!m_presetPreview)
        return;
    const int index = m_presetBox ? currentPresetIndex() : -1;
    if (index < 0 || index >= m_presets.size()) {
        m_updatingPreview = true;
        m_presetPreview->clear();
        m_updatingPreview = false;
        return;
    }
    const ScriptPreset::Preset& preset = m_presets.at(index);
    updatePresetParamVisibility();
    // 记住这次填的值：下次选同一预设自动带出（省得每次重选 loader / wic）。
    // 只记可见的：隐藏的参数不会把已存的值覆盖成空。
    QMap<QString, QString> remembered;
    for (int i = 0; i < preset.params.size(); ++i) {
        if (!presetParamVisible(i))
            continue;
        remembered.insert(preset.params.at(i).name, presetParamText(i));
    }
    m_tasks.config().setPresetValues(preset.id, remembered);
    // 手动编辑过：保留用户改的内容，不覆盖。
    if (!m_presetEdited) {
        m_updatingPreview = true;
        m_presetPreview->setPlainText(ScriptPreset::render(preset, presetValues()));
        m_updatingPreview = false;
    }
}

// 表单值变化：若预览被手动改过，先问是否用新值重新生成。
void MainWindow::onPresetFormChanged()
{
    if (m_presetEdited) {
        const auto choice = QMessageBox::question(this, QStringLiteral("覆盖手动编辑"),
            QStringLiteral("脚本预览已被手动编辑，"
                           "是否用表单值重新生成（放弃手动修改）？"),
            QMessageBox::Yes | QMessageBox::No, QMessageBox::Yes);
        if (choice == QMessageBox::Yes) {
            m_presetEdited = false;
            if (m_presetEditedLabel)
                m_presetEditedLabel->clear();
        }
    }
    updatePresetPreview();
}

// 用生成的脚本直接烧录：落盘到数据目录 scripts/<预设>.lst，再跑 uuu -b。
void MainWindow::flashPreset()
{
    const int index = m_presetBox ? currentPresetIndex() : -1;
    if (index < 0 || index >= m_presets.size())
        return;
    const ScriptPreset::Preset& preset = m_presets.at(index);

    QStringList missing;
    QStringList missingRequired;
    for (int i = 0; i < preset.params.size(); ++i) {
        const ScriptPreset::Param& param = preset.params.at(i);
        if (param.editable && !ScriptPreset::isChoice(param)
            && presetParamVisible(i) && presetParamText(i).isEmpty()) {
            // 面向用户：提示用中文说明，不显示脚本里的占位符名。
            const QString label = param.description.isEmpty()
                ? param.name : param.description;
            missing << label;
            if (param.required)
                missingRequired << label;
        }
    }
    if (!missing.isEmpty()) {
        QString text = QStringLiteral("这些参数还没有填：%1")
                           .arg(missing.join(QStringLiteral("、")));
        if (!missingRequired.isEmpty())
            text += QStringLiteral("\n其中必填：%1")
                        .arg(missingRequired.join(QStringLiteral("、")));
        QMessageBox::warning(this, QStringLiteral("参数未填"), text);
        return;
    }

    // 引导镜像 / 整卡镜像填反了：uuu 只会报「等待 Fastboot 超时」，这里直接拦下来。
    const QString swapped = swappedPresetFilesWarning(preset, presetValues());
    if (!swapped.isEmpty()) {
        QMessageBox::warning(this, QStringLiteral("文件可能填反了"), swapped);
        return;
    }

    const QString scriptDir = QDir(m_tasks.storageDir()).filePath(QStringLiteral("scripts"));
    QDir().mkpath(scriptDir);
    const QString path = QDir(scriptDir).filePath(preset.id + QStringLiteral(".lst"));
    QFile file(path);
    if (!file.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
        QMessageBox::warning(this, QStringLiteral("定制脚本"),
            QStringLiteral("写脚本失败：%1").arg(QDir::toNativeSeparators(path)));
        return;
    }
    // 手动编辑过：用预览区里的脚本；否则重新生成。
    // 默认内联真实路径：生成的脚本自包含路径，一条 `uuu -b 脚本` 就能跑。
    const QString script = m_presetEdited
        ? m_presetPreview->toPlainText() : ScriptPreset::render(preset, presetValues(), true);
    file.write(script.toUtf8());
    file.close();

    m_utilityResult->clear();
    // 目标介质传给后台：SD 卡流程不做 eMMC 专属的 saveenv/partconf 修复。
    const QString media = presetValues().value(QStringLiteral("_target_medium")).toLower();
    if (preset.group == QStringLiteral("单分区更新"))
        flashSelectedScript(path, media);
    else
        m_tasks.flashScript(path, QStringList(), media);
}

// 「保存脚本…」：把生成的脚本另存到别处。
void MainWindow::savePresetScript()
{
    const int index = m_presetBox ? currentPresetIndex() : -1;
    if (index < 0 || index >= m_presets.size())
        return;
    const ScriptPreset::Preset& preset = m_presets.at(index);
    const QString path = QFileDialog::getSaveFileName(
        this, QStringLiteral("保存脚本"),
        QDir(m_tasks.config().lastDir()).filePath(preset.id + QStringLiteral(".lst")),
        QStringLiteral("uuu 脚本 (*.lst *.uuu)"));
    if (path.isEmpty())
        return;
    QFile file(path);
    if (!file.open(QIODevice::WriteOnly | QIODevice::Truncate))
        return;
    // 导出可直接运行的脚本：笔记本路径直接写进脚本。
    const QString script = m_presetEdited
        ? m_presetPreview->toPlainText() : ScriptPreset::render(preset, presetValues(), true);
    file.write(script.toUtf8());
    m_log->appendPlainText(QStringLiteral("已导出脚本：%1")
                               .arg(QDir::toNativeSeparators(path)));
}

// 「导入脚本烧录…」：直接选一个 .lst / .uuu 交给 uuu -b 烧录，不用填表单。
// 配合「导出脚本…」用：导出的脚本已写入真实路径，导入即烧。
void MainWindow::importPresetScript()
{
    const QString path = QFileDialog::getOpenFileName(
        this, QStringLiteral("选择要烧录的脚本"),
        m_tasks.config().lastDir(),
        QStringLiteral("uuu 脚本 (*.lst *.uuu);;所有文件 (*)"));
    if (path.isEmpty())
        return;
    m_tasks.config().setLastDir(QFileInfo(path).absolutePath());
    m_utilityResult->clear();
    m_log->appendPlainText(QStringLiteral("导入脚本烧录：%1")
                               .arg(QDir::toNativeSeparators(path)));
    flashSelectedScript(path, {});
}

void MainWindow::flashSelectedScript(const QString& path, const QString& media)
{
    QStringList ports;
    for (const auto& device : m_tasks.devices())
        if (m_tasks.isScriptTarget(device) && !device.usbPath.isEmpty())
            ports << device.usbPath;
    if (ports.isEmpty()) {
        QMessageBox::information(this, QStringLiteral("单板烧录"), QStringLiteral("请先连接并检测目标板。"));
        return;
    }
    bool ok = false;
    const QString port = QInputDialog::getItem(this, QStringLiteral("单板烧录"),
        QStringLiteral("脚本 %1，只写入选定的 USB 设备：").arg(QFileInfo(path).fileName()),
        ports, 0, false, &ok);
    if (ok)
        m_utilityResult->setText(m_tasks.flashSelectedScript(path, media, port));
}

// 「发送命令」：把输入框里的一条命令发给停在 Fastboot 的板子。
// 普通命令走 FB: ucmd；以 - 开头或 FB:/SDP: 等阶段命令按 uuu 原样执行（见 TaskManager::sendManualCommand）。
void MainWindow::sendManualCommand()
{
    if (!m_manualEdit)
        return;
    const QString command = m_manualEdit->text().trimmed();
    if (command.isEmpty())
        return;
    m_manualEdit->clear();
    m_utilityResult->clear();
    m_tasks.sendManualCommand(command);
}

// 「刷新」：重新枚举 COM 口，尽量保留当前选择。
void MainWindow::refreshSerialPorts()
{
    if (!m_serialPortBox)
        return;
    // 选中的端口优先保留：刷新（如换板型重新标注）时别把用户刚选的端口冲掉。
    const QString saved = m_serial.isOpen()
        ? m_serial.portName()
        : (m_serialPortBox->currentData().toString().isEmpty()
               ? m_tasks.config().serialPort()
               : m_serialPortBox->currentData().toString());
    m_serialPorts = SerialConsole::availablePorts();
    const QSignalBlocker blocker(m_serialPortBox);
    m_serialPortBox->clear();
    const BoardProfile board = serialBoard();

    // 登录串口：板型给了相对位置（第 N 路）就按同一桥接芯片分组、按 COM 号排序取第 N 个，
    // 这样换电脑、COM 号变了也能自动选对；给了绝对 COM 号则优先用绝对号。
    const QString loginPort = loginPortByIndex(board);

    for (const SerialConsole::SerialPortEntry& entry : m_serialPorts) {
        // 板子的调试口标出来，免得选到电脑自带的虚拟口（如 Intel AMT）。
        QString label = entry.label();
        if (!loginPort.isEmpty() && entry.portName.compare(loginPort, Qt::CaseInsensitive) == 0) {
            label += QStringLiteral("（登录串口）");
        } else if (entry.looksLikeDebugUart()) {
            label += QStringLiteral("（疑似调试口）");
        }
        m_serialPortBox->addItem(label, entry.portName);
    }
    int at = m_serialPortBox->findData(saved);
    if (at < 0 && !loginPort.isEmpty())
        at = m_serialPortBox->findData(loginPort);
    if (at < 0) {
        // 没记住端口时自动选像调试口的那个，省得选到电脑自带的口。
        for (int i = 0; i < m_serialPorts.size(); ++i) {
            if (m_serialPorts.at(i).looksLikeDebugUart()) {
                at = i;
                break;
            }
        }
    }
    m_serialPortBox->setCurrentIndex(at >= 0 ? at : 0);
}

// 按相对位置找登录串口：板型给了绝对 COM 号就直接用；
// 否则按同一桥接芯片（VID/PID）分组、按 COM 号排序，取第 N 路（b*.loginSerialIndex）。
QString MainWindow::loginPortByIndex(const BoardProfile& board) const
{
    const auto comNumber = [](const QString& name) {
        const int at = name.indexOf(QRegularExpression(QStringLiteral("[0-9]")));
        return at < 0 ? 0 : name.mid(at).toInt();
    };
    // 桥接芯片的多路口在描述里带通道字母（如 USB-Enhanced-SERIAL-A/B/C/D）：
    // 第 N 路 = 第 N 个字母。注意 COM 号顺序常和通道顺序对不上（A=15、C=14），所以不能按 COM 号排。
    const auto channelIndex = [](const SerialConsole::SerialPortEntry& entry) {
        const int at = entry.description.indexOf(QStringLiteral("SERIAL-"));
        if (at < 0)
            return 0;
        const int idx = QStringLiteral("ABCD").indexOf(entry.description.at(at + 7).toUpper());
        return idx < 0 ? 0 : idx + 1;
    };

    // 板型给了绝对 COM 号，且这个口确实是调试桥接口时，优先用它。
    if (!board.loginSerial.isEmpty()) {
        for (const SerialConsole::SerialPortEntry& entry : m_serialPorts) {
            if (entry.portName.compare(board.loginSerial, Qt::CaseInsensitive) == 0
                && entry.looksLikeDebugUart())
                return entry.portName;
        }
    }
    if (board.loginSerialIndex <= 0)
        return QString();

    // 按同一桥接芯片（VID/PID）分组：登录口是这块芯片的第 N 路。
    QMap<QString, QVector<SerialConsole::SerialPortEntry>> groups;
    for (const SerialConsole::SerialPortEntry& entry : m_serialPorts) {
        const QString key = QStringLiteral("%1:%2").arg(entry.vendorId).arg(entry.productId);
        groups[key].push_back(entry);
    }

    // 调试桥接口通常是多路的：优先端口数最多、且像调试口的那一组。
    QVector<SerialConsole::SerialPortEntry> best;
    for (auto it = groups.constBegin(); it != groups.constEnd(); ++it) {
        QVector<SerialConsole::SerialPortEntry> group = it.value();
        if (group.size() < board.loginSerialIndex)
            continue;
        bool debugLike = false;
        for (const SerialConsole::SerialPortEntry& entry : group)
            debugLike |= entry.looksLikeDebugUart();
        if (!debugLike)
            continue;
        if (best.isEmpty() || group.size() > best.size())
            best = group;
    }
    if (best.isEmpty())
        return QString();

    // 组内有通道字母（CH34x/CH9114 等）就按字母取第 N 路；没有（FTDI 等）退回按 COM 号排。
    for (const SerialConsole::SerialPortEntry& entry : best) {
        if (channelIndex(entry) == board.loginSerialIndex)
            return entry.portName;
    }
    std::sort(best.begin(), best.end(),
              [&comNumber](const SerialConsole::SerialPortEntry& a,
                            const SerialConsole::SerialPortEntry& b) {
                  return comNumber(a.portName) < comNumber(b.portName);
              });
    return best.size() >= board.loginSerialIndex
        ? best.at(board.loginSerialIndex - 1).portName : QString();
}

// 自动选中并打开登录串口：板型定了、能定位到登录口、且串口没开时，
// 用默认波特率打开。换电脑 / 换口后 COM 号会变，这里按桥接芯片通道自动选，省得手动挑。
void MainWindow::autoOpenLoginPort()
{
    if (!m_serialPortBox || m_serial.isOpen())
        return;
    const QString port = loginPortByIndex(serialBoard());
    if (port.isEmpty())
        return;
    const int at = m_serialPortBox->findData(port);
    if (at < 0)
        return;
    m_serialPortBox->setCurrentIndex(at);
    bool ok = false;
    const int baud = m_serialBaudBox ? m_serialBaudBox->currentText().trimmed().toInt(&ok) : 0;
    m_serial.open(port, ok && baud > 0 ? baud : 115200);
}

// 「打开串口」/「关闭串口」。
void MainWindow::toggleSerial()
{
    if (m_serial.isOpen()) {
        m_serial.close();
        return;
    }
    const QString port = m_serialPortBox ? m_serialPortBox->currentData().toString() : QString();
    if (port.isEmpty()) {
        QMessageBox::information(this, QStringLiteral("打开串口"),
                                 QStringLiteral("没有可用串口。\n\n"
                                                "确认调试 USB 线已插到板子的 DEBUG UART 口，"
                                                "并在设备管理器里能看到 COM 口。"));
        return;
    }
    const int row = m_serialPortBox ? m_serialPortBox->currentIndex() : -1;
    const bool likely = row >= 0 && row < m_serialPorts.size()
        && m_serialPorts.at(row).looksLikeDebugUart();
    if (!likely && QMessageBox::question(
            this, QStringLiteral("打开串口"),
            QStringLiteral("%1 不像板子的调试口（板子一般是 CH34x / CH9114 / FTDI）。\n\n"
                               "确定要打开吗？").arg(port),
            QMessageBox::Yes | QMessageBox::No, QMessageBox::No) != QMessageBox::Yes)
        return;
    bool ok = false;
    const int baud = m_serialBaudBox->currentText().trimmed().toInt(&ok);
    if (!ok || baud <= 0) {
        QMessageBox::information(this, QStringLiteral("打开串口"),
                                 QStringLiteral("波特率要填数字，常用 115200。"));
        return;
    }
    if (!SerialConsole::isStandardBaud(baud)
        && QMessageBox::question(
            this, QStringLiteral("打开串口"),
            QStringLiteral("%1 不是常用波特率（板子一般是 115200）。\n\n"
                             "波特率不对只会收到乱码。确定要用它打开吗？").arg(baud),
            QMessageBox::Yes | QMessageBox::No, QMessageBox::No) != QMessageBox::Yes)
        return;
    m_serial.open(port, baud);
}

// 串口收到的数据：追加到接收区（自动滚到底）。
void MainWindow::onSerialReceived(const QString& text)
{
    if (!m_serialView || text.isEmpty())
        return;
    m_serialView->moveCursor(QTextCursor::End);
    m_serialView->insertPlainText(text);
    m_serialView->moveCursor(QTextCursor::End);

    // 从串口输出识别板子跑到哪一步：状态只前进（U-Boot → Linux 启动中 → 已进 Linux），
    // 免得后面的杂项输出把状态又退回去。重新打开串口时才重置。
    // 累积串口文本：uuu 不回传板端命令输出，板子 mmc part 打出来的分区表只能从串口拿。
    m_serialText += text;
    if (m_serialText.size() > 32768)
        m_serialText = m_serialText.right(32768);
    const SerialConsole::BoardState state = SerialConsole::detectBoardState(text);
    if (state != SerialConsole::BoardState::Unknown && state > m_serialBoardState)
        m_serialBoardState = state;
    const SerialConsole::BootMedium medium = SerialConsole::detectBootMedium(text);
    if (medium != SerialConsole::BootMedium::Unknown)
        m_serialMedium = medium;
    updateSerialStateLabel();
}

// 「发送」：把输入框里的一条 U-Boot 命令写到串口，并把发的内容记进接收区。
void MainWindow::sendSerial()
{
    if (!m_serialSendEdit)
        return;
    if (!m_serial.isOpen()) {
        QMessageBox::information(this, QStringLiteral("发送命令"),
                                 QStringLiteral("先打开串口。"));
        return;
    }
    const QString text = m_serialSendEdit->text();
    if (text.isEmpty())
        return;
    m_serial.send(text, m_serialEndBox ? m_serialEndBox->currentText() : QStringLiteral("CR"));
    onSerialReceived(text + QStringLiteral("\n"));
    m_serialSendEdit->clear();
}

void MainWindow::exportSerial()
{
    const QString path = QFileDialog::getSaveFileName(this, QStringLiteral("导出串口日志"),
                                                     QStringLiteral("serial-log.txt"),
                                                     QStringLiteral("Text (*.txt)"));
    if (path.isEmpty())
        return;
    QFile out(path);
    if (!out.open(QIODevice::WriteOnly | QIODevice::Text))
        return;
    out.write(m_serialView->toPlainText().toUtf8());
}

// 串口页提示：端口已可自动选择，这里不再展示板型/拨码说明。
void MainWindow::updateSerialHint()
{
    if (!m_serialHint)
        return;
    m_serialHint->clear();
    m_serialHint->setVisible(false);
}

// 板子状态：从串口输出识别，显示在串口页（进了 U-Boot / Linux / 登录界面）。
void MainWindow::updateSerialStateLabel()
{
    if (!m_serialStateLabel)
        return;
    QString text;
    if (!m_serial.isOpen()) {
        text = QStringLiteral("板子状态：串口未打开");
    } else {
        switch (m_serialBoardState) {
        case SerialConsole::BoardState::Uboot:
            text = QStringLiteral("板子状态：已进入 U-Boot 命令行");
            break;
        case SerialConsole::BoardState::LinuxBooting:
            text = QStringLiteral("板子状态：Linux 启动中…");
            break;
        case SerialConsole::BoardState::LinuxReady: {
            QString where;
            if (m_serialMedium == SerialConsole::BootMedium::Sd)
                where = QStringLiteral("（SD 卡启动）");
            else if (m_serialMedium == SerialConsole::BootMedium::Emmc)
                where = QStringLiteral("（eMMC 启动）");
            text = QStringLiteral("板子状态：已进入 Linux 登录界面%1").arg(where);
            break;
        }
        default:
            text = QStringLiteral("板子状态：等待板子输出…");
            break;
        }
    }
    m_serialStateLabel->setText(text);
}

// 定制脚本页的拨码提示：与「功能说明」里的拨码说明保持一致。
void MainWindow::updatePresetDipHint()
{
    if (!m_presetDipHint)
        return;
    const QString dip = presetDipGuide(activeBoard());
    QString html = dip.isEmpty()
        ? QStringLiteral("拨码：配置里还没填（见 docs/NXP板卡资料.md）")
        : dip.toHtmlEscaped();
    html += QStringLiteral("<br><a href=\"#guide\">拨码不清楚？点这里看说明</a>");
    m_presetDipHint->setText(html);
}

// 串口页的板型下拉：跨芯片列出全部板型（按芯片分组），默认选中烧录页当前板型。
void MainWindow::refreshSerialBoards()
{
    if (!m_serialBoardBox || !m_serialBoardModel)
        return;
    const QSignalBlocker blocker(m_serialBoardBox);
    m_serialBoardModel->clear();
    const QVector<ChipConfig> chips = m_tasks.config().chips();
    for (const ChipConfig& chip : chips) {
        if (chip.boards.isEmpty())
            continue;
        auto* header = new QStandardItem(chip.name);
        header->setFlags(Qt::NoItemFlags);
        header->setForeground(QBrush(QColor(QStringLiteral("#667085"))));
        QFont headerFont = font();
        headerFont.setBold(true);
        header->setFont(headerFont);
        m_serialBoardModel->appendRow(header);
        for (const BoardProfile& board : chip.boards) {
            auto* item = new QStandardItem(board.name);
            item->setData(board.id, Qt::UserRole);
            m_serialBoardModel->appendRow(item);
        }
    }
    const int at = m_serialBoardBox->findData(activeBoard().id);
    m_serialBoardBox->setCurrentIndex(at >= 0 ? at : 0);
    updateSerialHint();
}

// 串口页选中的板型：在全部芯片配置里按 id 找；找不到就回落到烧录页当前板型。
BoardProfile MainWindow::serialBoard()
{
    const QString id = m_serialBoardBox ? m_serialBoardBox->currentData().toString() : QString();
    if (!id.isEmpty()) {
        for (const ChipConfig& chip : m_tasks.config().chips()) {
            for (const BoardProfile& board : chip.boards) {
                if (board.id == id)
                    return board;
            }
        }
    }
    return activeBoard();
}

void MainWindow::onSerialBoardChanged(int index)
{
    Q_UNUSED(index);
    // 板型变了，端口列表的「（登录串口）」标注也要跟着变。
    refreshSerialPorts();
    updateSerialHint();
    // 串口调试区开着就重新自动选中并打开登录串口（换板子也能自动选对）。
    if (m_serialDiagnostic.panel && m_serialDiagnostic.panel->isVisible())
        autoOpenLoginPort();
}

// 「脚本」下拉：选中内置脚本名，或「自定义脚本文件…」选一个 .lst。
void MainWindow::onScriptChanged(int index)
{
    if (!m_scriptBox || index < 0)
        return;
    const QString data = m_scriptBox->currentData().toString();
    if (data != QLatin1String("__custom__")) {
        m_customScriptPath.clear();
        m_scriptChoice = data;
        m_scriptHint->clear();
        m_scriptHint->setToolTip(QString());
        updateUi();
        return;
    }
    chooseCustomScript();
}

// 「上传自定义脚本…」按钮：直接选一个 .lst；下拉里没有这一项时也能用。
void MainWindow::chooseCustomScript()
{
    if (!m_scriptBox)
        return;
    const int customIndex = m_scriptBox->findData(QStringLiteral("__custom__"));
    if (customIndex >= 0 && m_scriptBox->currentIndex() != customIndex) {
        // 切到「自定义脚本文件…」会触发 onScriptChanged，弹出文件选择。
        m_scriptBox->setCurrentIndex(customIndex);
        return;
    }
    const QString startDir = m_customScriptPath.isEmpty()
        ? m_tasks.config().lastDir()
        : QFileInfo(m_customScriptPath).absolutePath();
    const QString path = QFileDialog::getOpenFileName(
        this, QStringLiteral("选择自定义 uuu 脚本（.lst）"), startDir,
        QStringLiteral("uuu 脚本 (*.lst *.auto);;所有文件 (*)"));
    if (path.isEmpty()) {
        // 取消：回到介质默认脚本。
        m_customScriptPath.clear();
        m_scriptChoice.clear();
        updateBoards();
        return;
    }
    m_customScriptPath = path;
    m_scriptHint->setText(QStringLiteral("自定义：%1").arg(QFileInfo(path).fileName()));
    m_scriptHint->setToolTip(path);
    updateUi();
}

// 「查看脚本…」：自定义 .lst 用默认程序打开；内置脚本用 uuu -bshow 打到日志。
void MainWindow::showScriptContents()
{
    if (!m_customScriptPath.isEmpty()) {
        QDesktopServices::openUrl(QUrl::fromLocalFile(m_customScriptPath));
        m_log->appendPlainText(QStringLiteral("已打开自定义脚本：%1")
                                   .arg(QDir::toNativeSeparators(m_customScriptPath)));
        return;
    }
    const QString name = m_scriptBox && m_scriptBox->currentData().isValid()
        ? m_scriptBox->currentData().toString() : QString();
    openFlashDiagnostic(m_outputDiagnostic);
    if (name.isEmpty() || name == QLatin1String("__custom__")) {
        m_log->appendPlainText(QStringLiteral("没有可查看的脚本：先在「脚本」里选一个。"));
        return;
    }
    m_tasks.showScript(name);
}

// 「脚本写法说明」：优先打开随程序打包的说明；开发时回退到仓库里的 docs/。
void MainWindow::openScriptDoc()
{
    const QString name = QStringLiteral("docs/自定义脚本说明.md");
    const QStringList candidates = {
        QCoreApplication::applicationDirPath() + QLatin1Char('/') + name,
        QCoreApplication::applicationDirPath() + QStringLiteral("/../") + name,
    };
    for (const QString& path : candidates) {
        if (QFileInfo::exists(path)) {
            QDesktopServices::openUrl(QUrl::fromLocalFile(path));
            return;
        }
    }
    QMessageBox::information(this, QStringLiteral("脚本写法说明"),
        QStringLiteral("没找到说明文件 %1。\n发布包里它在程序目录的 docs 文件夹下。").arg(name));
}

// fatwrite 的 u-boot 设备变量：SD → ${sd_dev}，eMMC → ${emmc_dev}（由 u-boot 展开）。
QString MainWindow::fatDeviceVar() const
{
    return currentMedia() == QLatin1String("emmc") ? QStringLiteral("emmc_dev") : QStringLiteral("sd_dev");
}

// 刷新 FAT 分区列表：优先用调试串口里板子 mmc part 打出来的分区表（uuu 不回传板端文本）；
// 没有就跑一次 list_parts，再回退到主机侧解析的 wic。
void MainWindow::refreshFatPartitions()
{
    const QString media = currentMedia();
    if (!mediaSupportsFat(media)) {
        m_fatStatus->setText(QStringLiteral(
            "当前介质不支持 FAT 分区文件写入（仅 SD / eMMC）。"));
        return;
    }
    const QVector<FatPartition> fromSerial = OutputParser::parseMmcParts(serialPartitionText());
    if (!fromSerial.isEmpty()) {
        m_partsKey = fatPartsKey();
        m_tasks.setBoardPartitions(fromSerial, media);
        return;
    }
    m_partsKey = fatPartsKey();
    m_tasks.listFatPartitions(media);
}

// 串口里最后一段板子 mmc part 打出来的分区表；没有返回空。
QString MainWindow::serialPartitionText() const
{
    const QString marker = QStringLiteral("Partition Map for MMC device");
    const int at = m_serialText.lastIndexOf(marker, -1, Qt::CaseInsensitive);
    if (at < 0)
        return QString();
    return m_serialText.mid(at);
}

// 分区列表的 key：设备 / 介质 / 镜像任一变化都重新读取。
QString MainWindow::fatPartsKey() const
{
    const QVector<DeviceInfo> devices = m_tasks.devices();
    const QString usb = devices.size() == 1 ? devices.first().usbPath + "|" + devices.first().serial + "|" + devices.first().protocol : QString();
    return usb + QLatin1Char('|') + currentMedia() + QLatin1Char('|') + m_linuxEdit->text();
}

// 分区烧录（写 FAT 文件）：走 uuu 内置脚本 fat_write，要求板子在 Fastboot。
void MainWindow::writeFat(const QString& path, const QString& partitionId, const QString& targetName)
{
    if (auto outcome = findChild<QLabel*>(QStringLiteral("taskOutcome")))
        outcome->setText(QStringLiteral("写入：进行中    校验：未执行    重启验证：未执行"));
    m_utilityResult->clear();
    m_tasks.writeFatFile(path, currentMedia(), partitionId,
                         targetName.isEmpty() ? QFileInfo(path).fileName() : targetName);
}

// 目标文件名：内核 → Image；设备树 → 板子 dtb；其他 → 本地文件名。
QString MainWindow::fatTargetName()
{
    if (m_fatKernelBtn && m_fatKernelBtn->isChecked())
        return QStringLiteral("Image");
    if (m_fatDtbBtn && m_fatDtbBtn->isChecked()) {
        const QString dtb = activeBoard().dtb;
        return dtb.isEmpty() ? QStringLiteral("board.dtb") : dtb;
    }
    return m_fatLocalPath.isEmpty() ? QString() : QFileInfo(m_fatLocalPath).fileName();
}

// 「选择文件…」：只记录本地文件，不写。
void MainWindow::onFatChooseFile()
{
    if (m_tasks.isFlashing() || m_tasks.isUtilityRunning())
        return;
    const QString media = currentMedia();
    if (!mediaSupportsFat(media)) {
        m_fatStatus->setText(QStringLiteral(
            "当前介质不支持 FAT 分区文件写入（仅 SD / eMMC）。"));
        return;
    }
    QString startDir = m_tasks.config().lastDir();
    if (startDir.isEmpty())
        startDir = QStandardPaths::writableLocation(QStandardPaths::DownloadLocation);
    const QString filter = m_fatDtbBtn->isChecked()
        ? QStringLiteral("设备树 (*.dtb);;所有文件 (*)")
        : m_fatKernelBtn->isChecked()
            ? QStringLiteral("内核文件 (Image Image-* *.bin);;所有文件 (*)")
            : QStringLiteral("所有文件 (*)");
    const QString path = QFileDialog::getOpenFileName(
        this, QStringLiteral("选择要写入 FAT 分区的文件"), startDir, filter);
    if (path.isEmpty())
        return;
    const QString lowerName = QFileInfo(path).fileName().toLower();
    if (lowerName.endsWith(QStringLiteral(".wic")) || lowerName.contains(QStringLiteral(".wic."))) {
        QMessageBox::warning(this, QStringLiteral("请选择单个文件"),
            QStringLiteral("这是整盘镜像。更新启动文件时请选择单独的 Image、DTB 或测试文件；整盘镜像请用于整机烧录。"));
        return;
    }
    if (m_fatDtbBtn->isChecked() && !lowerName.endsWith(QStringLiteral(".dtb"))) {
        QMessageBox::warning(this, QStringLiteral("请选择设备树"),
            QStringLiteral("当前选择了设备树更新，请选择 .dtb 文件。"));
        return;
    }
    if (m_fatKernelBtn->isChecked() && lowerName.endsWith(QStringLiteral(".dtb"))) {
        QMessageBox::warning(this, QStringLiteral("请选择内核"),
            QStringLiteral("这是设备树文件。请选择内核 Image，或切换到设备树更新。"));
        return;
    }
    m_fatLocalPath = path;
    if (m_fatLocalLabel)
        m_fatLocalLabel->setText(QFileInfo(path).fileName());
    m_fatStatus->setText(QStringLiteral("已选择 %1。点「确认写入」写入目标分区。")
                             .arg(QFileInfo(path).fileName()));
    updateUi();
}

// 「确认写入」：把已选本地文件写入所选 FAT 分区。
void MainWindow::onFatConfirm()
{
    if (m_fatLocalPath.isEmpty() || !QFileInfo::exists(m_fatLocalPath)) {
        m_fatStatus->setText(QStringLiteral("请先点「选择文件…」选本地文件。"));
        return;
    }
    const QString lowerName = QFileInfo(m_fatLocalPath).fileName().toLower();
    if (lowerName.endsWith(QStringLiteral(".wic")) || lowerName.contains(QStringLiteral(".wic."))
        || (m_fatDtbBtn->isChecked() && !lowerName.endsWith(QStringLiteral(".dtb")))
        || (m_fatKernelBtn->isChecked() && lowerName.endsWith(QStringLiteral(".dtb")))) {
        QMessageBox::warning(this, QStringLiteral("文件与更新内容不匹配"),
            QStringLiteral("请重新选择与更新内容匹配的文件。整盘 .wic 镜像用于整机烧录。"));
        return;
    }
    onFatFileChosen(m_fatLocalPath);
}

void MainWindow::onFatFileChosen(const QString& path)
{
    if (path.isEmpty() || m_tasks.isFlashing() || m_tasks.isUtilityRunning())
        return;
    const QString media = currentMedia();
    if (!mediaSupportsFat(media)) {
        m_fatStatus->setText(QStringLiteral(
            "当前介质不支持 FAT 分区文件写入（仅 SD / eMMC）。"));
        return;
    }
    const QVector<DeviceInfo> devices = m_tasks.devices();
    if (devices.size() != 1 || !isFastbootDevice(devices.first())) {
        m_fatStatus->setText(QStringLiteral(
            "写入 FAT 分区要求设备停在 Fastboot。"));
        return;
    }
    if (!m_tasks.hasFatTable(media) || m_fatPartBox->currentIndex() < 0) {
        m_fatStatus->setText(QStringLiteral("请先读取板卡分区并选择已识别的 FAT 分区。"));
        return;
    }
    const QString key = fatPartsKey();
    const QString partition = m_fatPartBox->currentData().toString();
    const QString target = fatTargetName();
    const QString source = m_tasks.hasBoardTable(media)
        ? QStringLiteral("板卡实际读取") : QStringLiteral("系统镜像参考");
    const QString summary = QStringLiteral(
        "目标设备：USB %1\n目标介质：%2\n目标分区：%3\n分区来源：%4"
        "\n本地文件：%5\n\n将写入或覆盖的文件：%6")
        .arg(devices.first().usbPath, mediaDisplayName(media), m_fatPartBox->currentText(),
             source, QFileInfo(path).fileName(), target);
    if (QMessageBox::question(this, QStringLiteral("确认写入 FAT 分区"), summary,
            QMessageBox::Yes | QMessageBox::No, QMessageBox::No) == QMessageBox::Yes
        && key == fatPartsKey() && m_tasks.hasFatTable(media))
        writeFat(path, partition, target);
}

void MainWindow::onPartitionsChanged()
{
    const QVector<FatPartition> all = m_tasks.partitions();
    const QVector<FatPartition> fat = m_tasks.fatPartitions();
    const QVector<FatPartition>& shown = fat.isEmpty() ? all : fat;

    {
        const QSignalBlocker blocker(m_fatPartBox);
        m_fatPartBox->clear();
        for (const FatPartition& part : shown)
            m_fatPartBox->addItem(part.display(), part.writeArg(fatDeviceVar()));
    }

    const bool live = m_tasks.hasBoardTable(currentMedia());
    m_fatPartBox->setEnabled(live && !fat.isEmpty());
    if (fat.size() != 1 || !live)
        m_fatPartBox->setCurrentIndex(-1);
    if (live && !fat.isEmpty())
        m_fatStatus->setText(QStringLiteral("板端实读：%1 个 FAT 分区。选择分区和文件后确认写入。").arg(fat.size()));
    else if (live)
        m_fatStatus->setText(QStringLiteral("板卡未识别出 FAT 分区。请检查目标介质和分区格式，再点击「读取板卡分区」。"));
    else if (!fat.isEmpty())
        m_fatStatus->setText(QStringLiteral("板卡未返回分区表，当前列出镜像参考分区：%1 个。请核对实际板卡后再操作。").arg(fat.size()));
    else
        m_fatStatus->setText(QStringLiteral("未读取到分区：%1。请确认板卡进入 Fastboot 后重新读取，可展开串口调试查看原因。").arg(m_tasks.partitionsError()));
    updateUi();
}

ChipConfig MainWindow::activeChipConfig()
{
    const QVector<DeviceInfo> devices = m_tasks.devices();
    for (const DeviceInfo& device : devices) {
        if (m_tasks.isFlashTarget(device))
            return m_tasks.config().chipConfig(device.chip);
    }
    if (devices.size() == 1)
        return m_tasks.config().chipConfig(devices.first().chip);
    return m_tasks.config().defaultChipConfig();
}

BoardProfile MainWindow::activeBoard()
{
    const ChipConfig chip = activeChipConfig();
    const QString id = m_boardBox->currentData().toString();
    for (const BoardProfile& board : chip.boards) {
        if (board.id == id)
            return board;
    }
    if (chip.boards.isEmpty())
        return BoardProfile();
    return chip.boards.first();
}

void MainWindow::chooseBootloader()
{
    pickLocalFile(true);
}

void MainWindow::chooseLinux()
{
    pickLocalFile(false);
}

void MainWindow::pickLocalFile(bool bootloader)
{
    const QString downloads = QStandardPaths::writableLocation(QStandardPaths::DownloadLocation);
    const QStringList zips = downloadedZips();
    if (!zips.isEmpty() && (m_bootEdit->text().isEmpty() || m_linuxEdit->text().isEmpty())) {
        QMessageBox box(this);
        box.setIcon(QMessageBox::Question);
        box.setWindowTitle(QStringLiteral("找到已下载的镜像包"));
        QString text = QStringLiteral("在『下载』文件夹发现官方镜像包：\n%1\n\n"
                                     "它包含当前板型（%2）需要的 Bootloader 和 Linux 镜像。")
                           .arg(QFileInfo(zips.first()).fileName(), activeBoard().name);
        if (zips.size() > 1)
            text += QStringLiteral("\n共找到 %1 个可用包，这里用最新的一个。").arg(zips.size());
        text += QStringLiteral("\n\n要直接自动提取吗？大文件需要几分钟。");
        box.setText(text);
        auto useZip = box.addButton(QStringLiteral("自动提取（推荐）"), QMessageBox::AcceptRole);
        auto manual = box.addButton(QStringLiteral("手动选择文件…"), QMessageBox::ActionRole);
        box.addButton(QStringLiteral("取消"), QMessageBox::RejectRole);
        box.exec();
        if (box.clickedButton() == useZip) {
            runZipExtract(zips.first());
            return;
        }
        if (box.clickedButton() != manual)
            return;
    }

    const QString current = bootloader ? m_bootEdit->text() : m_linuxEdit->text();
    const QString currentDir = QFileInfo(current).absolutePath();
    QString dir;
    if (!current.isEmpty() && QFileInfo::exists(currentDir))
        dir = currentDir;
    else if (!downloads.isEmpty() && QFileInfo::exists(downloads))
        dir = downloads;
    else
        dir = m_tasks.config().lastDir();

    QString preselect;
    if (!zips.isEmpty() && QDir::cleanPath(dir) == QDir::cleanPath(downloads))
        preselect = zips.first();

    const QString filter = bootloader
        ? QStringLiteral("Bootloader 或官方镜像包 (*.bin* *.zip);;Bootloader (*.bin*);;官方镜像包 (*.zip);;所有文件 (*)")
        : QStringLiteral("Linux 镜像或官方镜像包 (*.wic *.wic.zst *.zip);;Linux 镜像 (*.wic *.wic.zst);;官方镜像包 (*.zip);;所有文件 (*)");
    const QString title = bootloader ? QStringLiteral("使用本地文件 - 选择 Bootloader")
                                   : QStringLiteral("使用本地文件 - 选择 Linux 镜像");
    const QString path = pickImageFileDialog(title, dir, filter, preselect);
    if (!path.isEmpty())
        applyLocalFile(path);
}

void MainWindow::applyLocalFile(const QString& path)
{
    if (QFileInfo(path).isDir()) {
        applyLocalDir(path);
        return;
    }

    if (path.endsWith(QLatin1String(".zip"), Qt::CaseInsensitive)) {
        runZipExtract(path);
        return;
    }

    // 压缩镜像（.wic.zst / .wic.zstd）：uuu 自己会流式解压，无需先解压
    // （真机验证：uuu 手册有 `-b emmc_all bootloader rootfs.wic.zstd`，二进制含 zstd 支持）。
    if (path.endsWith(QLatin1String(".wic.zst"), Qt::CaseInsensitive)
        || path.endsWith(QLatin1String(".wic.zstd"), Qt::CaseInsensitive)) {
        m_linuxEdit->setText(path);
        m_log->appendPlainText(QStringLiteral("已填入 Linux 镜像（压缩，烧录时 uuu 自动解压）：%1").arg(path));
        updateUi();
        return;
    }

    if (path.endsWith(QLatin1String(".wic"), Qt::CaseInsensitive)) {
        m_linuxEdit->setText(path);
        m_log->appendPlainText(QStringLiteral("已填入 Linux 镜像：%1").arg(path));
        updateUi();
        return;
    }

    const QString bootName = activeBoard().bootloader;
    const QString fileName = QFileInfo(path).fileName();
    if (!bootName.isEmpty() && fileName.startsWith(QLatin1String("imx-boot"), Qt::CaseInsensitive)
        && fileName.compare(bootName, Qt::CaseInsensitive) != 0) {
        QMessageBox box(this);
        box.setIcon(QMessageBox::Warning);
        box.setWindowTitle(QStringLiteral("Bootloader 可能不匹配"));
        box.setText(QStringLiteral("选择的文件：%1\n当前板型需要：%2\n\n"
                                   "文件名不一致，烧录后可能无法启动。仍要使用吗？")
                        .arg(fileName, bootName));
        auto useAnyway = box.addButton(QStringLiteral("仍然使用"), QMessageBox::AcceptRole);
        box.addButton(QStringLiteral("重新选择"), QMessageBox::RejectRole);
        box.exec();
        if (box.clickedButton() != useAnyway)
            return;
    }

    m_bootEdit->setText(path);
    m_log->appendPlainText(QStringLiteral("已填入 Bootloader：%1").arg(path));
    updateUi();
}

// 文件夹：不解压，直接在目录里按 cfg 的 [image] 规则匹配 Bootloader 与整盘镜像。
void MainWindow::applyLocalDir(const QString& dirPath)
{
    const ChipConfig chip = activeChipConfig();
    QDir dir(dirPath);
    if (!dir.exists()) {
        QMessageBox::warning(this, QStringLiteral("选择镜像包"),
                             QStringLiteral("文件夹不存在：%1").arg(dirPath));
        return;
    }

    // 递归收集文件夹（含一层子目录）里的全部文件，bootloader 与镜像都用。
    QStringList all;
    {
        const QStringList files = dir.entryList(QDir::Files | QDir::NoDotAndDotDot);
        for (const QString& name : files)
            all << dir.filePath(name);
        const QStringList subdirs = dir.entryList(QDir::Dirs | QDir::NoDotAndDotDot);
        for (const QString& sub : subdirs) {
            QDir sd(dir.filePath(sub));
            for (const QString& name : sd.entryList(QDir::Files | QDir::NoDotAndDotDot))
                all << sd.filePath(name);
        }
    }

    // 按 cfg 的 [image] 通配符规则找（多个规则按顺序，同规则按名字排序取第一个）。
    const auto find = [&all](const QString& filter) {
        const QStringList patterns =
            filter.split(QRegularExpression(QStringLiteral("\\s+")), Qt::SkipEmptyParts);
        for (const QString& path : all) {
            const QString name = QFileInfo(path).fileName();
            for (const QString& pattern : patterns) {
                const QRegularExpression re(
                    QRegularExpression::wildcardToRegularExpression(pattern),
                    QRegularExpression::CaseInsensitiveOption);
                if (re.match(name).hasMatch())
                    return path;
            }
        }
        return QString();
    };

    // Bootloader 优先认板型记的全名：`*.bin` 会先命中内核 `Image-*.bin`，
    // 全名不在时退回 `imx-boot*`，最后才用 cfg 的 [image] 规则。
    QString boot;
    const QString expectedBoot = activeBoard().bootloader;
    if (!expectedBoot.isEmpty()) {
        for (const QString& path : all) {
            if (QFileInfo(path).fileName().compare(expectedBoot, Qt::CaseInsensitive) == 0) {
                boot = path;
                break;
            }
        }
    }
    if (boot.isEmpty())
        boot = find(QStringLiteral("imx-boot*"));
    if (boot.isEmpty())
        boot = find(chip.bootloaderFilter);

    const QString image = find(chip.linuxFilter);

    QStringList notes;
    if (!boot.isEmpty()) {
        m_bootEdit->setText(boot);
        notes << QStringLiteral("启动文件：%1").arg(QFileInfo(boot).fileName());
    }
    if (!image.isEmpty()) {
        m_linuxEdit->setText(image);
        notes << QStringLiteral("系统镜像：%1").arg(QFileInfo(image).fileName());
    }

    if (boot.isEmpty() && image.isEmpty()) {
        QMessageBox::warning(this, QStringLiteral("选择镜像包"),
            QStringLiteral("这个文件夹里没有匹配的启动文件或系统镜像。\n"
                           "启动文件需匹配：%1\n系统镜像需匹配：%2")
                .arg(chip.bootloaderFilter, chip.linuxFilter));
        return;
    }

    m_log->appendPlainText(QStringLiteral("已从文件夹匹配：%1\n%2")
                               .arg(QDir::toNativeSeparators(dirPath), notes.join(QStringLiteral("；"))));
    updateUi();
}

QString MainWindow::findFileByName(const QString& name)
{
    if (name.isEmpty())
        return QString();

    QStringList roots;
    roots << m_tasks.config().lastDir()
          << QStandardPaths::writableLocation(QStandardPaths::DownloadLocation)
          << QStandardPaths::writableLocation(QStandardPaths::DesktopLocation);

    for (const QString& root : roots) {
        if (root.isEmpty() || !QFileInfo::exists(root))
            continue;
        QStringList pending;
        pending << root;
        for (int depth = 0; depth < 4 && !pending.isEmpty(); ++depth) {
            QStringList next;
            for (const QString& dir : pending) {
                const QString direct = QDir(dir).filePath(name);
                if (QFileInfo::exists(direct))
                    return direct;
                const QFileInfoList subdirs =
                    QDir(dir).entryInfoList(QDir::Dirs | QDir::NoDotAndDotDot);
                for (const QFileInfo& subdir : subdirs)
                    next << subdir.absoluteFilePath();
            }
            pending = next;
        }
    }
    return QString();
}

void MainWindow::exportConfig()
{
    const BoardProfile board = activeBoard();
    const QString boot = m_bootEdit->text().trimmed();
    const QString linux = m_linuxEdit->text().trimmed();

    QStringList missing;
    if (boot.isEmpty())
        missing << QStringLiteral("Bootloader：还没选");
    else if (!QFileInfo::exists(boot))
        missing << QStringLiteral("Bootloader：%1").arg(QDir::toNativeSeparators(boot));
    if (linux.isEmpty())
        missing << QStringLiteral("Linux 镜像：还没选");
    else if (!QFileInfo::exists(linux))
        missing << QStringLiteral("Linux 镜像：%1").arg(QDir::toNativeSeparators(linux));
    if (!missing.isEmpty()) {
        QMessageBox::warning(this, QStringLiteral("导出配置"),
            QStringLiteral("先选好两个文件再导出，点「使用本地文件…」重新选择：\n%1")
                .arg(missing.join(QLatin1Char('\n'))));
        return;
    }

    FlashPreset::Data data;
    data.boardId = board.id;
    data.bootloaderPath = boot;
    data.linuxImagePath = linux;

    QString name = QStringLiteral("flash-config.json");
    if (!board.id.isEmpty())
        name = QStringLiteral("flash-config-%1.json").arg(board.id);
    QString dir = m_tasks.config().lastDir();
    if (dir.isEmpty() || !QFileInfo::exists(dir))
        dir = QDir::homePath();
    const QString path = QFileDialog::getSaveFileName(this, QStringLiteral("导出配置"),
                                                      QDir(dir).filePath(name),
                                                      QStringLiteral("配置文件 (*.json)"));
    if (path.isEmpty())
        return;

    const QByteArray bytes = FlashPreset::encode(data).toUtf8();
    QSaveFile file(path);
    if (!file.open(QIODevice::WriteOnly) || file.write(bytes) != bytes.size() || !file.commit()) {
        QMessageBox::warning(this, QStringLiteral("导出配置"),
            QStringLiteral("无法写入文件：\n%1").arg(QDir::toNativeSeparators(path)));
        return;
    }

    m_log->appendPlainText(QStringLiteral("已导出配置：%1").arg(path));
    QMessageBox::information(this, QStringLiteral("导出配置"),
        QStringLiteral("已导出配置：\n%1\n\n板型：%2\n把这个文件发给同事，"
                       "对方用「导入配置…」就能得到同样的选择。")
            .arg(QDir::toNativeSeparators(path),
                 board.name.isEmpty() ? QStringLiteral("（未选）") : board.name));
}

void MainWindow::importConfig()
{
    QString dir = m_tasks.config().lastDir();
    if (dir.isEmpty() || !QFileInfo::exists(dir))
        dir = QDir::homePath();
    const QString path = QFileDialog::getOpenFileName(this, QStringLiteral("导入配置"), dir,
                                                      QStringLiteral("配置文件 (*.json)"));
    if (path.isEmpty())
        return;

    QFile file(path);
    if (!file.open(QIODevice::ReadOnly)) {
        QMessageBox::warning(this, QStringLiteral("导入配置"),
            QStringLiteral("无法读取文件：\n%1").arg(QDir::toNativeSeparators(path)));
        return;
    }
    const QString text = QString::fromUtf8(file.readAll());

    FlashPreset::Data data;
    QString error;
    if (!FlashPreset::decode(text, &data, &error)) {
        QMessageBox::warning(this, QStringLiteral("导入配置"), error);
        return;
    }

    applyPreset(data, path);
}

void MainWindow::applyPreset(const FlashPreset::Data& data, const QString& path)
{
    QStringList notes;

    if (data.boardId.isEmpty()) {
        notes << QStringLiteral("板型：配置里没有，保留现在的选择（%1）。")
                     .arg(m_boardBox->currentText());
    } else {
        const int index = m_boardBox->findData(data.boardId);
        if (index >= 0) {
            m_boardBox->setCurrentIndex(index);
            notes << QStringLiteral("板型：%1").arg(m_boardBox->itemText(index));
        } else {
            notes << QStringLiteral("板型：%1 不在当前列表，保留现在的选择（%2）。")
                         .arg(data.boardId, m_boardBox->currentText());
        }
    }

    const auto applyFile = [&](const QString& saved, QLineEdit* edit, const QString& what) {
        if (saved.isEmpty()) {
            notes << QStringLiteral("%1：配置里没有，保留现在的内容。").arg(what);
            return;
        }
        if (QFileInfo::exists(saved)) {
            edit->setText(saved);
            notes << QStringLiteral("%1：已填入 %2").arg(what, QFileInfo(saved).fileName());
            return;
        }
        const QString fileName = QFileInfo(saved).fileName();
        const QString found = findFileByName(fileName);
        if (!found.isEmpty()) {
            edit->setText(found);
            notes << QStringLiteral("%1：已在本机找到 %2").arg(what, fileName);
            return;
        }
        edit->setText(saved);
        notes << QStringLiteral("%1：未找到 %2，请点「使用本地文件…」选择。").arg(what, fileName);
    };
    applyFile(data.bootloaderPath, m_bootEdit, QStringLiteral("Bootloader"));
    applyFile(data.linuxImagePath, m_linuxEdit, QStringLiteral("Linux 镜像"));

    saveFiles();
    updateUi();

    m_log->appendPlainText(QStringLiteral("已导入配置：%1").arg(path));
    for (const QString& note : notes)
        m_log->appendPlainText(note);
    QMessageBox::information(this, QStringLiteral("导入配置"),
        QStringLiteral("已导入配置：%1\n\n%2")
            .arg(QFileInfo(path).fileName(), notes.join(QLatin1Char('\n'))));
}

QStringList MainWindow::downloadedZips()
{
    QStringList result;
    const QString downloads = QStandardPaths::writableLocation(QStandardPaths::DownloadLocation);
    const BoardProfile board = activeBoard();
    const ChipConfig chip = activeChipConfig();
    if (downloads.isEmpty() || board.id.isEmpty())
        return result;
    QDir dir(downloads);
    if (!dir.exists())
        return result;
    const QStringList names = dir.entryList({QStringLiteral("LF_v*.zip")}, QDir::Files, QDir::Time);
    for (const QString& name : names) {
        const QString path = dir.filePath(name);
        QVector<BspZipEntry> entries;
        QString error;
        if (!BspPackage::readEntries(path, &entries, &error))
            continue;
        const QStringList candidates =
            BspPackage::bootloaderCandidates(entries, chip.bootloaderFilter);
        if (candidates.isEmpty())
            continue;
        // 有可识别的 Bootloader 和整盘镜像才算可用的镜像包。
        if (BspPackage::imageCandidates(entries, chip.linuxFilter).isEmpty())
            continue;
        result << path;
    }
    return result;
}

QString MainWindow::pickImageFileDialog(const QString& title, const QString& dir,
                                       const QString& filter, const QString& preselect)
{
    QFileDialog dialog(this, title, dir, filter);
    dialog.setFileMode(QFileDialog::ExistingFile);
    if (!preselect.isEmpty())
        dialog.selectFile(preselect);
    if (dialog.exec() != QDialog::Accepted)
        return QString();
    const QStringList files = dialog.selectedFiles();
    return files.isEmpty() ? QString() : files.first();
}

void MainWindow::chooseUuu()
{
#if defined(Q_OS_WIN)
    const QString filter = QStringLiteral("uuu (uuu.exe)");
#else
    const QString filter = QStringLiteral("uuu (*)");
#endif
    const QString path = QFileDialog::getOpenFileName(this, QStringLiteral("选择 uuu"),
                                                      m_tasks.config().lastDir(), filter);
    if (path.isEmpty())
        return;
    m_tasks.setExecutable(path);
    m_holdResult = false;
    m_tasks.detect();
}

void MainWindow::downloadUuu()
{
    if (m_downloadReply) {
        QMessageBox::information(this, QStringLiteral("下载 UUU"), QStringLiteral("UUU 正在下载。"));
        return;
    }

    const QString defaultPath = QDir::homePath() + QStringLiteral("/uuu.exe");
    const QString path = QFileDialog::getSaveFileName(this, QStringLiteral("保存 UUU"),
                                                      defaultPath,
                                                      QStringLiteral("uuu (uuu.exe)"));
    if (path.isEmpty())
        return;

    m_downloadPath = path;
    m_banner->setText(QStringLiteral("正在获取 UUU 最新版本..."));
    m_hint->setText(QStringLiteral("正在连接 NXP 官方发布页"));
    QNetworkRequest request(QUrl(QStringLiteral(
        "https://api.github.com/repos/nxp-imx/mfgtools/releases/latest")));
    request.setHeader(QNetworkRequest::UserAgentHeader, QStringLiteral("nxp-uuu-flash-console"));
    QNetworkReply* reply = m_network.get(request);
    m_downloadReply = reply;
    connect(reply, &QNetworkReply::finished, this, [this, reply] {
        m_downloadReply = nullptr;
        reply->deleteLater();
        if (reply->error() != QNetworkReply::NoError) {
            m_downloadPath.clear();
            m_banner->setText(QStringLiteral("获取 UUU 失败"));
            m_hint->setText(reply->errorString());
            return;
        }

        const QJsonDocument document = QJsonDocument::fromJson(reply->readAll());
        if (!document.isObject()) {
            m_downloadPath.clear();
            m_banner->setText(QStringLiteral("获取 UUU 失败"));
            m_hint->setText(QStringLiteral("官方发布页返回了无效响应"));
            return;
        }
        const QJsonArray assets = document.object().value(QStringLiteral("assets")).toArray();
        const QString assetName =
#if defined(Q_OS_WIN)
            QStringLiteral("uuu.exe");
#else
            QStringLiteral("uuu");
#endif
        QJsonObject asset;
        for (const QJsonValue& value : assets) {
            const QJsonObject candidate = value.toObject();
            if (candidate.value(QStringLiteral("name")).toString() == assetName) {
                asset = candidate;
                break;
            }
        }

        const QString url = asset.value(QStringLiteral("browser_download_url")).toString();
        const QString digest = asset.value(QStringLiteral("digest")).toString();
        if (url.isEmpty() || !digest.startsWith(QStringLiteral("sha256:"))) {
            m_downloadPath.clear();
            m_banner->setText(QStringLiteral("下载 UUU 失败"));
            m_hint->setText(QStringLiteral("官方发布未提供可校验的 SHA-256"));
            return;
        }

        m_banner->setText(QStringLiteral("正在下载 UUU..."));
        m_hint->setText(QStringLiteral("来源：NXP 官方发布页"));
        m_downloadReply = m_network.get(QNetworkRequest(QUrl(url)));
        connect(m_downloadReply, &QNetworkReply::downloadProgress, this,
                [this](qint64 received, qint64 total) {
            if (total > 0)
                m_banner->setText(QStringLiteral("正在下载 UUU：%1%").arg(received * 100 / total));
        });
        connect(m_downloadReply, &QNetworkReply::finished, this, [this, digest] {
            QNetworkReply* download = m_downloadReply;
            m_downloadReply = nullptr;
            download->deleteLater();
            const QByteArray data = download->readAll();
            const QByteArray actual = QCryptographicHash::hash(data, QCryptographicHash::Sha256).toHex();
            const QByteArray expected = digest.mid(qstrlen("sha256:")).toLatin1().toLower();
            if (download->error() != QNetworkReply::NoError) {
                m_banner->setText(QStringLiteral("下载 UUU 失败"));
                m_hint->setText(download->errorString());
                m_downloadPath.clear();
                return;
            }
            if (actual != expected) {
                m_banner->setText(QStringLiteral("下载 UUU 失败"));
                m_hint->setText(QStringLiteral("SHA-256 校验失败，文件未保存"));
                m_downloadPath.clear();
                return;
            }

            QSaveFile file(m_downloadPath);
            if (!file.open(QIODevice::WriteOnly) || file.write(data) != data.size() || !file.commit()) {
                m_banner->setText(QStringLiteral("保存 UUU 失败"));
                m_hint->setText(QStringLiteral("无法写入选择的文件"));
                m_downloadPath.clear();
                return;
            }
#if defined(Q_OS_UNIX)
            QFile::setPermissions(m_downloadPath, QFileDevice::ReadOwner | QFileDevice::WriteOwner
                | QFileDevice::ExeOwner);
#endif
            m_tasks.setExecutable(m_downloadPath);
            m_downloadPath.clear();
            m_banner->setText(QStringLiteral("UUU 下载完成，正在检测设备..."));
            m_tasks.detect();
        });
    });
}

void MainWindow::exportLog()
{
    const QString suggested = m_task.id.isEmpty()
        ? QStringLiteral("uuu-log.txt")
        : m_task.id + QStringLiteral(".txt");
    const QString path = QFileDialog::getSaveFileName(this, QStringLiteral("导出日志"), suggested,
                                                      QStringLiteral("Text (*.txt)"));
    if (path.isEmpty())
        return;

    QString content;
    if (!m_task.logPath.isEmpty() && QFileInfo::exists(m_task.logPath)) {
        QFile file(m_task.logPath);
        if (file.open(QIODevice::ReadOnly | QIODevice::Text))
            content = QString::fromUtf8(file.readAll());
    } else {
        content = m_log->toPlainText();
    }
    QFile out(path);
    if (!out.open(QIODevice::WriteOnly | QIODevice::Text))
        return;
    out.write(content.toUtf8());
}

void MainWindow::openHistory()
{
    TaskHistoryDialog dialog(m_tasks.history(), this);
    dialog.exec();
}

void MainWindow::chooseDataDir()
{
    const QString current = m_tasks.storageDir();
    QMessageBox box(this);
    box.setIcon(QMessageBox::Information);
    box.setWindowTitle(QStringLiteral("数据保存位置"));
    box.setText(QStringLiteral(
        "烧录记录（tasks.json）和日志（logs 文件夹）保存在：\n%1\n\n"
        "当前共 %2 条记录。这是电脑上的文件，和板子的存储介质无关。")
        .arg(QDir::toNativeSeparators(current))
        .arg(m_tasks.history().size()));
    auto change = box.addButton(QStringLiteral("更改…"), QMessageBox::AcceptRole);
    auto open = box.addButton(QStringLiteral("打开文件夹"), QMessageBox::ActionRole);
    auto reset = box.addButton(QStringLiteral("恢复默认"), QMessageBox::ActionRole);
    box.addButton(QStringLiteral("关闭"), QMessageBox::RejectRole);
    box.exec();

    if (box.clickedButton() == open) {
        QDesktopServices::openUrl(QUrl::fromLocalFile(current));
        return;
    }
    if (box.clickedButton() == reset) {
        if (m_tasks.config().dataDir().isEmpty()) {
            QMessageBox::information(this, QStringLiteral("数据保存位置"),
                QStringLiteral("已经是默认位置：\n%1").arg(QDir::toNativeSeparators(current)));
            return;
        }
        m_tasks.config().setDataDir(QString());
        m_tasks.reloadHistory();
        updateUi();
        QMessageBox::information(this, QStringLiteral("数据保存位置"),
            QStringLiteral("已恢复默认位置：\n%1").arg(QDir::toNativeSeparators(m_tasks.storageDir())));
        return;
    }
    if (box.clickedButton() != change)
        return;
    if (m_tasks.isFlashing() || m_extractor.isRunning()) {
        QMessageBox::information(this, QStringLiteral("数据保存位置"),
            QStringLiteral("正在烧录或解包，等任务结束后再改。"));
        return;
    }

    const QString dir = QFileDialog::getExistingDirectory(
        this, QStringLiteral("选择数据保存文件夹"), current);
    if (dir.isEmpty() || QDir::cleanPath(dir) == QDir::cleanPath(current))
        return;
    if (!QFileInfo(dir).isWritable()) {
        QMessageBox::warning(this, QStringLiteral("数据保存位置"),
            QStringLiteral("这个文件夹不能写入，换一个试试：\n%1")
                .arg(QDir::toNativeSeparators(dir)));
        return;
    }

    QMessageBox ask(this);
    ask.setIcon(QMessageBox::Question);
    ask.setWindowTitle(QStringLiteral("数据保存位置"));
    ask.setText(QStringLiteral(
        "新位置：%1\n\n要把现有的记录和日志复制过去吗？原位置的文件不会删除。")
        .arg(QDir::toNativeSeparators(dir)));
    auto copyBtn = ask.addButton(QStringLiteral("复制过去（推荐）"), QMessageBox::AcceptRole);
    ask.addButton(QStringLiteral("不复制"), QMessageBox::ActionRole);
    auto cancelBtn = ask.addButton(QStringLiteral("取消"), QMessageBox::RejectRole);
    ask.exec();
    if (ask.clickedButton() == cancelBtn)
        return;

    if (ask.clickedButton() == copyBtn) {
        const QString oldLogs = m_tasks.logDirectory();
        const QString rel = QDir(current).relativeFilePath(oldLogs);
        const QString newLogs = rel.isEmpty() || rel.startsWith(QStringLiteral(".."))
            ? QDir(dir).filePath(QStringLiteral("logs"))
            : QDir(dir).filePath(rel);
        QDir().mkpath(newLogs);
        const QDir srcLogs(oldLogs);
        for (const QFileInfo& fi : srcLogs.entryInfoList(QDir::Files)) {
            const QString target = QDir(newLogs).filePath(fi.fileName());
            if (!QFileInfo::exists(target))
                QFile::copy(fi.absoluteFilePath(), target);
        }
        const QString oldTasks = QDir(current).filePath(QStringLiteral("tasks.json"));
        const QString newTasks = QDir(dir).filePath(QStringLiteral("tasks.json"));
        if (QFileInfo::exists(oldTasks) && !QFileInfo::exists(newTasks))
            QFile::copy(oldTasks, newTasks);
    }

    m_tasks.config().setDataDir(QDir::cleanPath(dir));
    m_tasks.reloadHistory();
    updateUi();
    QMessageBox::information(this, QStringLiteral("数据保存位置"),
        QStringLiteral("已切换。记录和日志现在保存在：\n%1")
            .arg(QDir::toNativeSeparators(m_tasks.storageDir())));
}

void MainWindow::goMaskrom()
{
    QMessageBox::information(this, QStringLiteral("进入串行下载"),
        QStringLiteral(
            "1. 断电：关掉电源开关，或拔掉供电线。\n"
            "2. 拨启动拨码到「串行下载」。\n"
            "   FRDM-IMX95-PRO：SW4 = x 0 0 1（1=ON，0=OFF）。\n"
            "   参考：串行下载 x001，SD 卡启动 x011，eMMC x010（拨码位置以板子手册为准）。\n"
            "3. USB 线插到下载口（不是调试串口，也不是 PD 供电口）。\n"
            "4. 上电或按复位（拨码要断电重上电才生效）。\n"
            "5. 回到主界面执行「检测设备」。\n\n"
            "检测不到时，打开设备管理器确认插的是哪个口：\n"
            "· 出现四路 COM（FT4232H / CH344 / CH9114）＝插了调试串口，换下载口。\n"
            "· 出现 Unknown USB Device（Descriptor Request Failed）＝换 USB 2.0 口、换数据线后重试。\n"
            "· 完全没有新设备＝口或线不对。"));
}

void MainWindow::openDownloadPage()
{
    const ChipConfig chip = activeChipConfig();
    const QString page = chip.downloadPage.isEmpty()
        ? QStringLiteral("https://www.nxp.com/design/design-center/software/embedded-software/i-mx-software/"
                         "embedded-linux-for-i-mx-applications-processors:IMXLINUX")
        : chip.downloadPage;
    QDesktopServices::openUrl(QUrl(page));
    m_log->appendPlainText(QStringLiteral("已打开 NXP 官网下载页。下载完成后回到这里点「使用本地文件…」，文件一般在『下载』文件夹。"));
}

void MainWindow::openGettingStarted()
{
    const ChipConfig chip = activeChipConfig();
    const QString page = chip.guidePage.isEmpty()
        ? QStringLiteral("https://www.nxp.com/design/design-center/development-boards-and-designs/FRDM-IMX95-PRO")
        : chip.guidePage;
    QDesktopServices::openUrl(QUrl(page));
    m_log->appendPlainText(QStringLiteral("已打开 NXP 官网下载页。下载完成后回到这里点「使用本地文件…」，文件一般在『下载』文件夹。"));
}

// 填充「脚本」下拉：内置脚本 + 「自定义脚本文件…」，保留当前选择。
void MainWindow::updateScriptBox()
{
    if (!m_scriptBox)
        return;
    const ChipConfig chip = activeChipConfig();
    const QString key = chip.name + QLatin1Char('|') + currentMedia()
        + QLatin1Char('|') + m_scriptChoice + QLatin1Char('|') + m_customScriptPath;
    if (key == m_scriptKey && m_scriptBox->count() > 0)
        return;
    m_scriptKey = key;

    const QSignalBlocker blocker(m_scriptBox);
    m_scriptBox->clear();
    for (const QString& name : chip.scriptNames())
        m_scriptBox->addItem(name, name);
    m_scriptBox->addItem(QStringLiteral("自定义脚本文件…"), QStringLiteral("__custom__"));

    QString want = m_customScriptPath.isEmpty() ? m_scriptChoice : QStringLiteral("__custom__");
    if (want.isEmpty())
        want = chip.scripts.value(currentMedia(), chip.script);
    int index = m_scriptBox->findData(want);
    if (index < 0)
        index = 0;
    m_scriptBox->setCurrentIndex(index);

    if (!m_customScriptPath.isEmpty()) {
        m_scriptHint->setText(QStringLiteral("自定义：%1").arg(QFileInfo(m_customScriptPath).fileName()));
        m_scriptHint->setToolTip(m_customScriptPath);
    } else {
        m_scriptHint->clear();
        m_scriptHint->setToolTip(QString());
    }
}

// 阶段条标题随目标介质走：换介质要立刻反映到「写入 X」。
void MainWindow::updateStageTitles()
{
    if (m_stageTitles.size() != 4)
        return;
    m_stageTitles[2] = QStringLiteral("写入 %1").arg(mediaDisplayName(currentMedia()));
    for (int i = 0; i < m_steps.size() && i < m_stageTitles.size(); ++i)
        m_steps[i]->setText(m_stageTitles.at(i));
}

// 右列「烧录脚本」显示实际会跑的东西：自定义 .lst 显示内容，内置脚本显示 uuu 命令。
QString MainWindow::jobScriptText(const QString& scriptName, const QString& media) const
{
    if (!m_customScriptPath.isEmpty()) {
        QFile file(m_customScriptPath);
        if (!file.open(QIODevice::ReadOnly | QIODevice::Text))
            return QStringLiteral("无法读取脚本：%1")
                .arg(QDir::toNativeSeparators(m_customScriptPath));
        QString text = QString::fromUtf8(file.readAll());
        constexpr int kMaxChars = 8000;
        if (text.size() > kMaxChars)
            text = text.left(kMaxChars) + QStringLiteral("\n…（已截断）");
        return text;
    }

    // 内置脚本显示 uuu -bshow 的真实正文；没收录时回退到脚本名。
    Q_UNUSED(media);
    const QString name = scriptName.isEmpty() ? QStringLiteral("sd_all") : scriptName;
    const QString text = ScriptBuilder::templateText(name);
    return text.isEmpty() ? name : text;
}

void MainWindow::updateBoards()
{
    const ChipConfig chip = activeChipConfig();
    updateScriptBox();
    // 缓存键含板型：换板型时介质列表要跟着变（不同板型支持的介质不同）。
    const QString boardCacheKey = chip.name + QLatin1Char('|')
        + (m_boardBox ? m_boardBox->currentData().toString() : QString());
    if (m_boardChip == boardCacheKey && m_boardBox->count() > 0)
        return;

    m_boardChip = boardCacheKey;
    {
        const QSignalBlocker blocker(m_boardBox);
        m_boardBox->clear();
        for (const BoardProfile& board : chip.boards)
            m_boardBox->addItem(board.name, board.id);

        const QString saved = m_tasks.config().boardId();
        const QString want = saved.isEmpty() ? chip.defaultBoardId : saved;
        const int index = m_boardBox->findData(want);
        m_boardBox->setCurrentIndex(index >= 0 ? index : 0);
        m_tasks.config().setBoardId(m_boardBox->currentData().toString());
    }

    if (m_mediaBox) {
        const QSignalBlocker blocker(m_mediaBox);
        m_mediaBox->clear();
        // 介质列表按板型取：板型自己列了介质就用它，否则用芯片级。
        const QString boardId = m_boardBox ? m_boardBox->currentData().toString() : QString();
        const BoardProfile board = activeBoard();
        for (const QString& media : chip.mediaForBoard(boardId)) {
            // 目标介质后附上 uuu 实际写入的 mmc 设备号（b*.mmcSd / b*.mmcEmmc），
            // 便于操作员核对 uuu 烧的是不是自己选的介质。
            const QString mmc = media == QLatin1String("sd") ? board.mmcSd
                : media == QLatin1String("emmc") ? board.mmcEmmc : QString();
            const QString label = mmc.isEmpty()
                ? mediaDisplayName(media)
                : QStringLiteral("%1（mmc %2）").arg(mediaDisplayName(media), mmc);
            m_mediaBox->addItem(label, media);
        }
        int mediaIndex = m_mediaBox->findData(m_tasks.config().mediaId());
        if (mediaIndex < 0)
            mediaIndex = m_mediaBox->findData(chip.mediaDefault);
        m_mediaBox->setCurrentIndex(mediaIndex >= 0 ? mediaIndex : 0);
        m_tasks.config().setMediaId(m_mediaBox->currentData().toString());
    }

    updateStageTitles();
    updateSerialHint();
    updatePresetDipHint();
    updateSerialStateLabel();
}

void MainWindow::chooseZip()
{
    if (m_extractor.isRunning()) {
        QMessageBox::information(this, QStringLiteral("选择镜像包"),
                                  QStringLiteral("正在解包，请稍候。"));
        return;
    }

    const BoardProfile board = activeBoard();
    if (board.id.isEmpty()) {
        QMessageBox::warning(this, QStringLiteral("选择镜像包"),
                             QStringLiteral("配置里没有板型列表，无法自动挑选文件。"));
        return;
    }

    const QString downloads = QStandardPaths::writableLocation(QStandardPaths::DownloadLocation);
    QString dir = m_tasks.config().lastDir();
    if (!downloads.isEmpty() && QFileInfo::exists(downloads))
        dir = downloads;

    // 选择镜像包：官方 zip（解压自动挑两个文件）/ 单个文件 / 文件夹（后两者不解压，直接匹配）。
    QFileDialog dialog(this, QStringLiteral("选择镜像包 / 文件 / 文件夹"), dir);
    dialog.setFileMode(QFileDialog::ExistingFiles);
    dialog.setOption(QFileDialog::ShowDirsOnly, false);
    dialog.setNameFilter(QStringLiteral("镜像包或文件 (*.zip *.wic *.wic.zst *.bin *.img);;所有文件 (*)"));
    if (dialog.exec() != QDialog::Accepted)
        return;
    const QStringList picked = dialog.selectedFiles();
    if (picked.isEmpty())
        return;
    const QString path = picked.first();
    const QFileInfo info(path);

    if (info.isDir()) {
        applyLocalDir(path);   // 文件夹：按名字匹配里面的文件，不解压
        return;
    }
    applyLocalFile(path);      // zip 走解压；wic/bin 直接填入
}

void MainWindow::runZipExtract(const QString& zipPath)
{
    if (m_extractor.isRunning()) {
        QMessageBox::information(this, QStringLiteral("从官方 zip 提取"),
                                  QStringLiteral("正在解包，请稍候。"));
        return;
    }

    const BoardProfile board = activeBoard();
    if (board.id.isEmpty()) {
        QMessageBox::warning(this, QStringLiteral("从官方 zip 提取"),
                             QStringLiteral("配置里没有板型列表，无法自动挑选文件。"));
        return;
    }

    QVector<BspZipEntry> entries;
    QString error;
    if (!BspPackage::readEntries(zipPath, &entries, &error)) {
        QMessageBox::warning(this, QStringLiteral("从官方 zip 提取"), error);
        return;
    }

    QString bootName;
    QString wicName;
    const ChipConfig chip = activeChipConfig();
    const QStringList bootCandidates =
        BspPackage::bootloaderCandidates(entries, chip.bootloaderFilter);
    if (bootCandidates.isEmpty()) {
        QMessageBox::warning(this, QStringLiteral("从官方 zip 提取"),
            QStringLiteral("镜像包里没有可识别的 Bootloader（imx-boot* / *flash*.bin）。\n当前板型：%1").arg(board.name));
        return;
    }
    const QStringList imageOptions =
        BspPackage::imageCandidates(entries, chip.linuxFilter);
    if (imageOptions.isEmpty()) {
        QMessageBox::warning(this, QStringLiteral("从官方 zip 提取"),
            QStringLiteral("镜像包里没有可识别的整盘镜像（*.wic / *.wic.zst / *.img）。\n当前板型：%1").arg(board.name));
        return;
    }

    // Bootloader：优先板型配置的名字，否则包里只有一个就用它，多个则列出来让操作员选/搜索。
    bootName = board.bootloader;
    if (!bootCandidates.contains(bootName, Qt::CaseInsensitive))
        bootName.clear();
    if (bootName.isEmpty() && bootCandidates.size() == 1)
        bootName = bootCandidates.first();
    if (bootName.isEmpty() || bootCandidates.size() > 1) {
        const int preselect = bootCandidates.indexOf(bootName);
        bool ok = false;
        const QString picked = QInputDialog::getItem(this,
            QStringLiteral("选择 Bootloader"),
            QStringLiteral("镜像包里的 Bootloader 变体（当前板型：%1）。请选择或输入后确认：").arg(board.name),
            bootCandidates, preselect >= 0 ? preselect : 0, true, &ok);
        if (!ok || picked.trimmed().isEmpty())
            return;
        bootName = picked.trimmed();
    }

    // 镜像：包里只有一个就直接用，多个则列出来让操作员选/搜索。
    wicName = imageOptions.size() == 1 ? imageOptions.first() : QString();
    if (wicName.isEmpty()) {
        bool ok = false;
        const QString picked = QInputDialog::getItem(this,
            QStringLiteral("选择镜像"),
            QStringLiteral("镜像包里的整盘镜像变体（当前板型：%1）。请选择后确认：").arg(board.name),
            imageOptions, 0, false, &ok);
        if (!ok || picked.trimmed().isEmpty())
            return;
        wicName = picked.trimmed();
    }

    QString matchedBoot;
    if (!BspPackage::selectImages(entries, bootName, wicName, &matchedBoot, &wicName, &error)) {
        QMessageBox::warning(this, QStringLiteral("从官方 zip 提取"),
                             error + QStringLiteral("\n当前板型：%1").arg(board.name));
        return;
    }
    bootName = matchedBoot;

    const QFileInfo zipInfo(zipPath);
    const QString destDir = QDir(zipInfo.absolutePath()).filePath(zipInfo.completeBaseName());
    const QString bootPath = QDir(destDir).filePath(bootName);
    const QString wicPath = QDir(destDir).filePath(wicName);

    if (QFileInfo::exists(bootPath) && QFileInfo::exists(wicPath)) {
        m_bootEdit->setText(bootPath);
        m_linuxEdit->setText(wicPath);
        m_log->appendPlainText(QStringLiteral("已有解包结果，直接使用：%1").arg(destDir));
        updateUi();
        return;
    }

    quint64 needed = 0;
    for (const BspZipEntry& entry : entries) {
        if (entry.name == bootName || entry.name == wicName)
            needed += entry.size;
    }
    const QStorageInfo storage(zipInfo.absolutePath());
    const double margin = 1073741824.0;
    if (storage.isValid() && needed > 0
        && static_cast<double>(storage.bytesAvailable()) < static_cast<double>(needed) + margin) {
        QMessageBox::warning(this, QStringLiteral("磁盘空间不足"),
            QStringLiteral("解包需要约 %1 GB，当前可用 %2 GB。\n请清理空间或换一个磁盘后再试。")
                .arg(static_cast<double>(needed) / margin, 0, 'f', 1)
                .arg(static_cast<double>(storage.bytesAvailable()) / margin, 0, 'f', 1));
        return;
    }

    const QString version = BspPackage::inferVersion(zipPath);
    QStringList members;
    members << bootName << wicName;
    if (!m_extractor.start(zipPath, members, destDir, &error)) {
        QMessageBox::warning(this, QStringLiteral("从官方 zip 提取"), error);
        return;
    }

    m_extractZip = zipPath;
    m_extractDir = destDir;
    m_extractMembers = members;
    m_extractStart = QDateTime::currentDateTime();
    m_log->appendPlainText(QStringLiteral("开始解包：%1").arg(zipPath));
    m_log->appendPlainText(QStringLiteral("板型：%1").arg(board.name));
    m_log->appendPlainText(QStringLiteral("Bootloader：%1").arg(bootName));
    m_log->appendPlainText(QStringLiteral("Linux 镜像：%1").arg(wicName));
    m_log->appendPlainText(QStringLiteral("解包目录：%1（版本 %2）")
                               .arg(destDir, version.isEmpty() ? QStringLiteral("未识别") : version));
    m_log->appendPlainText(QStringLiteral("大文件需要几分钟，请勿关闭程序。"));
    updateUi();
}

void MainWindow::onExtractFinished(bool ok, const QString& message)
{
    const QString zipPath = m_extractZip;
    const QString destDir = m_extractDir;
    const QStringList members = m_extractMembers;
    m_extractZip.clear();
    m_extractDir.clear();
    m_extractMembers.clear();

    if (!ok) {
        m_log->appendPlainText(QStringLiteral("解包失败：%1").arg(message));
        QMessageBox::warning(this, QStringLiteral("从官方 zip 提取"), message);
        updateUi();
        return;
    }

    QString bootPath;
    QString wicPath;
    for (const QString& member : members) {
        const QString path = QDir(destDir).filePath(member);
        if (member.contains(QStringLiteral(".wic")))
            wicPath = path;
        else
            bootPath = path;
    }
    if (!bootPath.isEmpty())
        m_bootEdit->setText(bootPath);
    if (!wicPath.isEmpty())
        m_linuxEdit->setText(wicPath);

    m_log->appendPlainText(QStringLiteral("解包完成：%1").arg(destDir));
    QMessageBox::information(this, QStringLiteral("从官方 zip 提取"),
        QStringLiteral("已解出并填入两个文件：\n%1\n%2\n\n来源包：%3")
            .arg(QFileInfo(bootPath).fileName(), QFileInfo(wicPath).fileName(),
                 QFileInfo(zipPath).fileName()));
    updateUi();
}

void MainWindow::about()
{
    const QString api = m_api && m_api->port() != 0
        ? QStringLiteral("http://127.0.0.1:%1/v1/health").arg(m_api->port())
        : QStringLiteral("未启动");
    QMessageBox::about(this, QStringLiteral("关于"),
                       QStringLiteral("NXP UUU Flash Console\n"
                                      "烧录 i.MX 8 / i.MX 9。介质：SD、eMMC、NAND、QSPI NOR、SPI NAND、NVMe。\n"
                                      "多块板同时烧录。\n"
                                      "本机 API：%1").arg(api));
}

void MainWindow::onTask(const TaskRecord& task)
{
    m_task = task;
    const bool busy = m_tasks.isFlashing();
    const QVector<TaskRecord> batch = m_tasks.lastBatch();
    if (busy) {
        m_holdResult = false;
        int sum = 0;
        TaskStage stage = TaskStage::Finish;
        for (const TaskRecord& item : m_tasks.running()) {
            sum += item.percent;
            if (static_cast<int>(item.stage) < static_cast<int>(stage))
                stage = item.stage;
        }
        const int count = m_tasks.running().size();
        const int percent = count == 0 ? task.percent : sum / count;
        TaskRecord view = task;
        view.state = TaskState::Running;
        view.stage = stage;
        view.percent = percent;
        view.message = QStringLiteral("烧录中（%1 台）").arg(count);
        updateStages(stage, TaskState::Running);
        updateResult(view);
        m_progress->setValue(percent);
    } else if (batch.size() > 1
               && (task.state == TaskState::Succeeded || task.state == TaskState::Failed
                   || task.state == TaskState::Cancelled)) {
        int ok = 0;
        int failed = 0;
        int cancelled = 0;
        for (const TaskRecord& item : batch) {
            if (item.state == TaskState::Succeeded)
                ++ok;
            else if (item.state == TaskState::Cancelled)
                ++cancelled;
            else if (item.state == TaskState::Failed)
                ++failed;
        }
        m_holdResult = true;
        m_task.state = failed ? TaskState::Failed
                              : (ok == 0 && cancelled > 0 ? TaskState::Cancelled : TaskState::Succeeded);
        m_task.message = QStringLiteral("成功 %1 台，失败 %2 台，取消 %3 台").arg(ok).arg(failed).arg(cancelled);
        updateStages(TaskStage::Finish, m_task.state);
        m_result->setText(m_task.message);
        m_bootCheck->setVisible(false);
        m_progress->setValue(100);
    } else {
        if (task.state == TaskState::Succeeded || task.state == TaskState::Failed
            || task.state == TaskState::Cancelled)
            m_holdResult = true;
        updateStages(task.stage, task.state);
        updateResult(task);
        m_progress->setValue(task.state == TaskState::Idle ? 0 : task.percent);
    }
    const bool flashJustFinished = m_wasFlashing && !busy;
    m_wasFlashing = busy;
    updateUi();
    if (flashJustFinished && !m_tasks.isQuitting())
        maybeAutoVerify();
    if (m_tasks.isQuitting() && !m_tasks.isFlashing())
        close();
}

void MainWindow::onLog(const QString& taskId, const QString& text)
{
    Q_UNUSED(taskId);
    m_log->appendPlainText(text);
}

void MainWindow::onUtility(const QString& title, bool ok, const QString& message)
{
    if (auto outcome = findChild<QLabel*>(QStringLiteral("taskOutcome"))) {
        if (title == QStringLiteral("写入 FAT 分区文件"))
            outcome->setText(ok ? QStringLiteral("写入：完成    校验：未执行    重启验证：未执行")
                                : QStringLiteral("写入：未完成    校验：未执行    重启验证：未执行"));
        else if (title == QStringLiteral("读回校验"))
            outcome->setText(ok ? QStringLiteral("读回校验：通过（范围见详细结果）    重启验证：未执行")
                                : QStringLiteral("读回校验：未通过或已取消    重启验证：未执行"));
    }
    if (ok) {
        m_utilityResult->setStyleSheet(QStringLiteral("color:#067647;font-weight:400;"));
        if (title == QStringLiteral("读回校验")) {
            const QString media = currentMedia();
            m_utilityResult->setText(
                mediaVerifySkipBytes(media) > 0
                    ? QStringLiteral("读回校验成功：卡上 8MB 之后的内容与文件一致（uuu 逐段比对 CRC32，退出码 0）。\n"
                                     "前 8MB 是启动区：单独烧的 Bootloader，不在比对范围内。")
                    : QStringLiteral("读回校验成功：卡上内容与文件一致（uuu 逐段比对 CRC32，退出码 0）。"));
        } else if (title == QStringLiteral("手动命令")) {
            m_utilityResult->setText(
                QStringLiteral("命令已执行：uuu 输出 %1。")
                    .arg(message.isEmpty() ? QStringLiteral("Okay") : message));
        } else if (title == QStringLiteral("写入 FAT 分区文件")) {
            m_utilityResult->setText(QStringLiteral("文件写入完成。读回校验：未执行；重启验证：未执行。"));
        } else {
            m_utilityResult->setText(
                QStringLiteral("重启设备成功：uuu 输出 %1，板子会重新启动。")
                    .arg(message.isEmpty() ? QStringLiteral("Okay") : message));
        }
    } else if (message == QStringLiteral("已取消。")) {
        // 用户手动停掉（多半是卡在 Fastboot 等待）：中性提示，不当成失败。
        m_utilityResult->setStyleSheet(QStringLiteral("color:#344054;font-weight:400;"));
        m_utilityResult->setText(QStringLiteral("%1已取消。").arg(title));
    } else {
        m_utilityResult->setStyleSheet(QStringLiteral("color:#b42318;font-weight:400;"));
        m_utilityResult->setText(QStringLiteral("%1失败：%2")
                                    .arg(title,
                                         message.isEmpty() ? QStringLiteral("uuu 退出码非 0") : message)
                                 + utilityFixHint(message));
    }
    updateUi();
}

QString MainWindow::utilityFixHint(const QString& message) const
{
    // 只在 uuu 报「等不到设备」时给修复意见；依据本机检测到的设备状态，不猜测。
    if (!message.contains(QStringLiteral("Wait for Known USB Device")))
        return QString();

    const QVector<DeviceInfo> devices = m_tasks.devices();
    if (devices.isEmpty()) {
        return QStringLiteral("\n修复意见：uuu 现在检测不到设备（检测列表为空）。"
                              "读回校验 / 重启设备 / 手动命令都要求板子停在 Fastboot 模式："
                              "先完成一次烧录，设备会停在 Fastboot；"
                              "如果板子已断电或已从介质启动，把启动拨码拨到 x 0 0 1（串行下载），"
                              "断电重新上电，再重新烧录。");
    }
    if (devices.size() > 1) {
        return QStringLiteral("\n修复意见：检测到多台设备（%1 台），只接一台再试。")
            .arg(devices.size());
    }

    const DeviceInfo& device = devices.first();
    if (device.protocol.compare(QStringLiteral("SDPS"), Qt::CaseInsensitive) == 0) {
        return QStringLiteral("\n修复意见：板子当前是串行下载模式（uuu 检测到：芯片 %1，协议 %2）。"
                              "读回校验 / 重启设备 / 手动命令都要求板子停在 Fastboot 模式："
                              "先完成一次烧录，设备会停在 Fastboot。")
            .arg(device.chip.isEmpty() ? QStringLiteral("未识别") : device.chip,
                 device.protocol.isEmpty() ? QStringLiteral("SDPS") : device.protocol);
    }

    return QString();
}

// 烧录中的顶部状态文案（PRD 3.4）：按阶段流转。
static QString flashStageText(TaskStage stage)
{
    switch (stage) {
    case TaskStage::WaitDevice:
        return QStringLiteral("等待设备接入：请确认拨码置于串行下载模式，USB 接入下载口并上电");
    case TaskStage::LoadBootloader:
        return QStringLiteral("阶段 1/3：正在通过 BootROM 加载 Bootloader…");
    case TaskStage::WaitFastboot:
        return QStringLiteral("阶段 2/3：正在加载 SPL 与 U-Boot 并跳转…");
    case TaskStage::FlashImage:
        return QStringLiteral("阶段 3/3：已进入 Fastboot，正在写入分区与配置…");
    case TaskStage::Finish:
        return QStringLiteral("烧录完成！请断电并将拨码切换回目标启动介质");
    }
    return QString();
}

// 换板 / 设备变化时：上一块板的「烧录任务」结果（阶段条、进度、结果、勾选）
// 对当前板子是误导，清空回初始态。历史任务记录（tasks.json）不受影响。
void MainWindow::resetTaskPanel()
{
    for (int i = 0; i < m_steps.size() && i < m_stageTitles.size(); ++i)
        paintStep(m_steps.at(i), m_stageTitles.at(i), QStringLiteral("pending"));
    m_progress->setValue(0);
    m_result->setText(QStringLiteral("—"));
    m_bootCheck->setVisible(false);
    m_task = TaskRecord();
    m_holdResult = false;
}

void MainWindow::updateStages(TaskStage stage, TaskState state)
{
    if (m_steps.size() != 4)
        return;
    const QStringList& titles = m_stageTitles;
    int current = -1;
    switch (stage) {
    case TaskStage::LoadBootloader: current = 0; break;
    case TaskStage::WaitFastboot: current = 1; break;
    case TaskStage::FlashImage: current = 2; break;
    case TaskStage::Finish: current = 3; break;
    case TaskStage::WaitDevice: current = -1; break;
    }
    for (int i = 0; i < 4; ++i) {
        QString mode = QStringLiteral("pending");
        if (state == TaskState::Succeeded) {
            mode = QStringLiteral("done");
        } else if (state == TaskState::Failed || state == TaskState::Cancelled) {
            const int failedAt = current < 0 ? 0 : current;
            if (i < failedAt)
                mode = QStringLiteral("done");
            else if (i == failedAt)
                mode = QStringLiteral("failed");
        } else if (state == TaskState::Running) {
            const int active = current < 0 ? 0 : current;
            if (i < active)
                mode = QStringLiteral("done");
            else if (i == active)
                mode = QStringLiteral("current");
        }
        paintStep(m_steps.at(i), titles.at(i), mode);
    }
}

void MainWindow::updateResult(const TaskRecord& task)
{
    if (task.state == TaskState::Succeeded) {
        if (auto outcome = findChild<QLabel*>(QStringLiteral("taskOutcome")))
            outcome->setText(QStringLiteral("写入：完成    校验：待执行或进行中    重启验证：未执行"));
        m_result->setText(QStringLiteral("写入完成（退出码 %1，耗时 %2）。校验和重启结果请查看下方提示。")
                              .arg(task.exitCode)
                              .arg(durationText(task.startedAt, task.endedAt)));
        m_bootCheck->setVisible(true);
        const QSignalBlocker blocker(m_bootCheck);
        m_bootCheck->setChecked(task.bootChecked);
    } else if (task.state == TaskState::Failed) {
        if (auto outcome = findChild<QLabel*>(QStringLiteral("taskOutcome")))
            outcome->setText(QStringLiteral("写入：失败    校验：未确认    重启验证：未执行"));
        if (task.message.contains(QStringLiteral("失败步骤："))) {
            // 已带自动分析：直接展示「失败步骤 + 原因 + 建议」。
            m_result->setText(QStringLiteral("失败，退出码 %1\n%2")
                                  .arg(task.exitCode).arg(task.message));
        } else {
            const QString code = flashErrorText(task.errorCode);
            m_result->setText(code.isEmpty()
                ? QStringLiteral("失败，退出码 %1，%2").arg(task.exitCode).arg(task.message)
                : QStringLiteral("失败，退出码 %1，%2（%3）").arg(task.exitCode).arg(task.message, code));
        }
        m_bootCheck->setVisible(false);
    } else if (task.state == TaskState::Cancelled) {
        m_result->setText(QStringLiteral("已取消"));
        m_bootCheck->setVisible(false);
    } else if (task.state == TaskState::Running) {
        if (auto outcome = findChild<QLabel*>(QStringLiteral("taskOutcome")))
            outcome->setText(QStringLiteral("写入：进行中    校验：未执行    重启验证：未执行"));
        m_result->setText(task.message.isEmpty() ? QStringLiteral("烧录中") : task.message);
        m_bootCheck->setVisible(false);
    } else {
        m_result->setText(QStringLiteral("—"));
        m_bootCheck->setVisible(false);
    }
}

void MainWindow::updateSdInfo()
{
    const QVector<TaskRecord> history = m_tasks.history();
    const TaskRecord* last = nullptr;
    for (const TaskRecord& task : history) {
        if (task.state == TaskState::Succeeded || task.state == TaskState::Failed
            || task.state == TaskState::Cancelled) {
            last = &task;
            break;
        }
    }

    if (!last) {
        m_sdInfo->setStyleSheet(QStringLiteral("color:#667085;font-weight:400;"));
        m_sdInfo->setText(
            QStringLiteral("无烧录记录。"));
        return;
    }

    QString version = BspPackage::inferVersion(last->linuxImagePath);
    if (version.isEmpty())
        version = BspPackage::inferVersion(last->bootloaderPath);

    QStringList parts;
    if (!version.isEmpty())
        parts << QStringLiteral("LF %1").arg(version);
    if (!last->boardName.isEmpty())
        parts << last->boardName;
    const QDateTime when = last->endedAt.isValid() ? last->endedAt : last->startedAt;
    if (when.isValid())
        parts << when.toString(QStringLiteral("MM-dd HH:mm"));

    if (last->state == TaskState::Succeeded)
        parts << QStringLiteral("成功");
    else if (last->state == TaskState::Cancelled)
        parts << QStringLiteral("未完成（已取消），需要重新烧录");
    else
        parts << QStringLiteral("未完成，这张卡需要重新烧录");

    m_sdInfo->setStyleSheet(last->state == TaskState::Succeeded
        ? QStringLiteral("color:#067647;font-weight:400;")
        : QStringLiteral("color:#b42318;font-weight:400;"));
    m_sdInfo->setText(QStringLiteral("上次烧录：%1").arg(parts.join(QStringLiteral(" · "))));
}

void MainWindow::updateUi()
{
    const bool flashing = m_tasks.isFlashing();
    const bool detecting = m_tasks.isDetecting();
    const bool extracting = m_extractor.isRunning();
    const bool utilityRunning = m_tasks.isUtilityRunning();
    const QVector<DeviceInfo> devices = m_tasks.devices();
    const QString error = m_tasks.detectError();
    const FlashError errorCode = m_tasks.detectErrorCode();
    const bool toolMissing = errorCode == FlashError::ToolMissing;
    const bool configBad = !m_tasks.config().chipConfigValid();
    const QString media = currentMedia();

    updateBoards();
    updateStageTitles();
    updateSdInfo();

    // 设备指纹变化（换板 / 拔插 / 芯片不同）且无任务在跑 → 重置任务面板。
    QString deviceKey = devices.isEmpty() ? QStringLiteral("none") : devices.first().chip + devices.first().protocol + devices.first().usbPath;
    if (deviceKey != m_lastDeviceKey) {
        m_lastDeviceKey = deviceKey;
        if (!flashing && !m_holdResult)
            resetTaskPanel();
    }

    // 板子停在 Fastboot 后自动读一次分区表（用于 FAT 分区文件写入）。
    const bool fbDevice = devices.size() == 1 && isFastbootDevice(devices.first());
    if (mediaSupportsFat(media) && !flashing && !detecting && !extracting && !utilityRunning) {
        const QString key = fatPartsKey();
        if (key != m_partsKey) {
            m_partsKey = key;
            m_tasks.listFatPartitions(media);
        }
    }

    m_detectBtn->setEnabled(!flashing && !detecting && !extracting);
    m_cancelBtn->setEnabled(flashing || extracting || utilityRunning);
    m_bootEdit->setEnabled(!flashing && !extracting);
    m_linuxEdit->setEnabled(!flashing && !extracting);
    m_bootBrowse->setEnabled(!flashing && !extracting);
    m_linuxBrowse->setEnabled(!flashing && !extracting);
    m_boardBox->setEnabled(!flashing && !extracting);
    if (m_mediaBox)
        m_mediaBox->setEnabled(!flashing && !extracting);
    if (m_scriptBox)
        m_scriptBox->setEnabled(!flashing && !extracting);
    if (m_scriptShowBtn)
        m_scriptShowBtn->setEnabled(!flashing && !detecting && !extracting && !utilityRunning);
    if (m_scriptUploadBtn)
        m_scriptUploadBtn->setEnabled(!flashing && !extracting);
    if (m_importBtn)
        m_importBtn->setEnabled(!flashing && !extracting);
    if (m_exportBtn)
        m_exportBtn->setEnabled(!flashing && !extracting);
    const auto markMissing = [](QLabel* label, const QString& path) {
        if (!path.isEmpty() && !QFileInfo::exists(path))
            label->setText(QStringLiteral("文件不存在"));
        else
            label->clear();
    };
    const auto showFile = [](QLabel* name, const QString& path) {
        if (path.isEmpty()) {
            name->setText(QStringLiteral("未选择"));
            name->setToolTip(QString());
            return;
        }
        name->setText(QFileInfo(path).fileName());
        name->setToolTip(path);
    };
    showFile(m_bootName, m_bootEdit->text());
    showFile(m_linuxName, m_linuxEdit->text());
    markMissing(m_bootMissing, m_bootEdit->text());
    markMissing(m_linuxMissing, m_linuxEdit->text());

    const QString bootVersion = BspPackage::inferVersion(m_bootEdit->text());
    const QString linuxVersion = BspPackage::inferVersion(m_linuxEdit->text());
    m_versionMismatch = !bootVersion.isEmpty() && !linuxVersion.isEmpty()
        && bootVersion != linuxVersion;
    if (m_versionMismatch) {
        m_versionHint->setStyleSheet(QStringLiteral("color:#b42318;font-weight:400;"));
        m_versionHint->setText(
            QStringLiteral("版本不一致：启动文件 %1，系统镜像 %2。请重新选择镜像包。")
                .arg(bootVersion, linuxVersion));
    } else if (!bootVersion.isEmpty()) {
        m_versionHint->setStyleSheet(QStringLiteral("color:#667085;font-weight:400;"));
        m_versionHint->setText(QStringLiteral("启动文件版本：%1").arg(bootVersion));
    } else if (!linuxVersion.isEmpty()) {
        m_versionHint->setStyleSheet(QStringLiteral("color:#667085;font-weight:400;"));
        m_versionHint->setText(QStringLiteral("系统镜像版本：%1").arg(linuxVersion));
    } else if (QFileInfo::exists(m_bootEdit->text())) {
        m_versionHint->setStyleSheet(QStringLiteral("color:#667085;font-weight:400;"));
        m_versionHint->setText(QStringLiteral("文件已就绪。"));
    } else {
        m_versionHint->setStyleSheet(QStringLiteral("color:#667085;font-weight:400;"));
        m_versionHint->setText(QStringLiteral("未选择镜像。"));
    }

    QVector<DeviceInfo> ready;
    QVector<DeviceInfo> skipped;
    for (const DeviceInfo& device : devices) {
        if (m_tasks.isFlashTarget(device))
            ready.push_back(device);
        else
            skipped.push_back(device);
    }

    QStringList readyChips;
    for (const DeviceInfo& device : ready) {
        if (!device.chip.isEmpty() && !readyChips.contains(device.chip))
            readyChips << device.chip;
    }
    const bool mixedChips = readyChips.size() > 1;

    QString chip = QStringLiteral("—");
    QString protocol = QStringLiteral("—");
    QString usb = QStringLiteral("—");

    // 板子当前协议（SDPS / SDP / FB …）：读取分区、读回校验都要求 FB，
    // 不显示出来的话用户不知道板子其实不在 Fastboot。
    if (!ready.isEmpty()) {
        protocol = ready.first().protocol;
        usb = ready.first().usbPath;
    } else if (!devices.isEmpty()) {
        protocol = devices.first().protocol;
        usb = devices.first().usbPath;
    }
    if (protocol.isEmpty())
        protocol = QStringLiteral("—");
    if (usb.isEmpty())
        usb = QStringLiteral("—");
    QString hint;
    QString banner = QStringLiteral("未连接");
    QString bannerBg = QStringLiteral("#eef2f6");
    QString bannerFg = QStringLiteral("#344054");
    QString dot = QStringLiteral("#98a2b3");

    if (flashing && m_tasks.running().size() > 1) {
        chip = QStringLiteral("%1 台烧录中").arg(m_tasks.running().size());
    } else if (flashing) {
        chip = QStringLiteral("烧录中");
    } else if (ready.size() == 1) {
        chip = QStringLiteral("已连接");
    } else if (ready.size() > 1) {
        chip = QStringLiteral("%1 台已连接").arg(ready.size());
    } else if (!devices.isEmpty()) {
        // 板子在 Fastboot：不能整卡烧录，但可读取分区 / 分区烧录，别写成「不可烧录」。
        chip = devices.first().protocol.compare(QStringLiteral("FB"), Qt::CaseInsensitive) == 0
            ? QStringLiteral("已连接（Fastboot）")
            : QStringLiteral("已连接，不可烧录");
    }

    if (utilityRunning) {
        banner = m_tasks.utilityTitle() + QStringLiteral("中");
        bannerBg = QStringLiteral("#fffaeb");
        bannerFg = QStringLiteral("#b54708");
        dot = QStringLiteral("#f79009");
    } else if (extracting) {
        banner = QStringLiteral("正在解包");
        hint = QStringLiteral("正在从官方镜像包解出文件，大文件需要几分钟，请勿关闭程序。");
        bannerBg = QStringLiteral("#fffaeb");
        bannerFg = QStringLiteral("#b54708");
        dot = QStringLiteral("#f79009");
    } else if (toolMissing) {
        banner = error;
        hint = error;
        bannerBg = QStringLiteral("#fef3f2");
        bannerFg = QStringLiteral("#b42318");
        dot = QStringLiteral("#f04438");
    } else if (flashing) {
        // 按阶段流转顶部状态：等设备黄色，加载/写入蓝色。
        banner = flashStageText(m_task.stage);
        // 烧录中把正在烧的设备列出来：几台、哪几台一眼看得到（设备框此时被禁用，看不到列表）。
        const QVector<TaskRecord> runningTasks = m_tasks.running();
        if (runningTasks.size() > 1) {
            QStringList rows;
            rows << QStringLiteral("正在烧录 %1 台：").arg(runningTasks.size());
            for (const TaskRecord& item : runningTasks) {
                const QString path = item.device.usbPath.isEmpty()
                    ? QStringLiteral("—") : item.device.usbPath;
                rows << QStringLiteral("%1  %2").arg(path, item.device.chip);
            }
            hint = rows.join(QLatin1Char('\n'));
        }
        if (m_task.stage == TaskStage::WaitDevice) {
            bannerBg = QStringLiteral("#fffaeb");
            bannerFg = QStringLiteral("#b54708");
            dot = QStringLiteral("#f79009");
        } else {
            bannerBg = QStringLiteral("#eff8ff");
            bannerFg = QStringLiteral("#175cd3");
            dot = QStringLiteral("#2e90fa");
        }
    } else if (devices.isEmpty()) {
        if (!error.isEmpty()) {
            banner = error;
            hint = error;
        } else {
            hint = QStringLiteral("未检测到设备。串行下载步骤见菜单「进入串行下载」。");
        }
        bannerBg = QStringLiteral("#fef3f2");
        bannerFg = QStringLiteral("#b42318");
        dot = QStringLiteral("#f04438");
    } else if (ready.isEmpty()) {
        const DeviceInfo& device = devices.first();
        if (device.protocol.compare(QStringLiteral("FB"), Qt::CaseInsensitive) == 0) {
            // 板子在 Fastboot：读取分区、分区烧录都可用，只有整卡烧录才要串行下载。
            banner = QStringLiteral("板子在 Fastboot");
            QStringList rows;
            for (const DeviceInfo& item : devices)
                rows << item.raw;
            rows << QStringLiteral("Fastboot 下可「读取分区」、分区烧录（写 FAT 文件）。");
            rows << QStringLiteral("整卡烧录需要串行下载（SDPS/SDP）："
                                   "断电后保持串行下载拨码并重新上电，再执行「检测设备」。");
            hint = rows.join(QLatin1Char('\n'));
            bannerBg = QStringLiteral("#eff8ff");
            bannerFg = QStringLiteral("#175cd3");
            dot = QStringLiteral("#2e90fa");
        } else {
            banner = flashErrorText(FlashError::WrongDevice);
            QStringList rows;
            for (const DeviceInfo& item : devices)
                rows << item.raw;
            rows << flashErrorText(FlashError::WrongDevice);
            if (isSerialDownload(device.protocol) && !m_tasks.config().hasChip(device.chip))
                rows << QStringLiteral("uuu 检测到芯片 %1，没有对应的配置文件。").arg(device.chip);
            else
                rows << QStringLiteral("uuu 检测到：协议 %1，芯片 %2；烧录要求：协议 SDPS 或 SDP，且芯片已有配置。")
                            .arg(device.protocol.isEmpty() ? QStringLiteral("（空）") : device.protocol,
                                 device.chip.isEmpty() ? QStringLiteral("未识别") : device.chip);
            hint = rows.join(QLatin1Char('\n'));
            bannerBg = QStringLiteral("#fef3f2");
            bannerFg = QStringLiteral("#b42318");
            dot = QStringLiteral("#f04438");
        }
    } else {
        banner = ready.size() == 1
            ? QStringLiteral("已连接可烧录")
            : QStringLiteral("已连接 %1 台可烧录").arg(ready.size());
        QStringList rows;
        for (const DeviceInfo& device : ready)
            rows << QStringLiteral("%1  %2  %3").arg(device.usbPath, device.chip, device.protocol);
        if (!skipped.isEmpty()) {
            rows << QStringLiteral("以下设备本次不烧：");
            for (const DeviceInfo& device : skipped)
                rows << device.raw;
        }
        if (mixedChips) {
            banner = QStringLiteral("已连接 %1 台，芯片不一致").arg(ready.size());
            rows.prepend(QStringLiteral("检测到 %1 种可烧录芯片（%2），"
                                          "但整批共用同一份 Bootloader 与镜像，可能烧错。"
                                          "请只保留一种芯片后重试。")
                             .arg(readyChips.size())
                             .arg(readyChips.join(QStringLiteral("、"))));
            hint = rows.join(QLatin1Char('\n'));
            bannerBg = QStringLiteral("#fffaeb");
            bannerFg = QStringLiteral("#b54708");
            dot = QStringLiteral("#f79009");
        } else {
            hint = ready.size() > 1 || !skipped.isEmpty() ? rows.join(QLatin1Char('\n')) : QString();
            bannerBg = QStringLiteral("#ecfdf3");
            bannerFg = QStringLiteral("#067647");
            dot = QStringLiteral("#12b76a");
        }
    }

    if (!flashing && m_holdResult) {
        if (m_task.state == TaskState::Succeeded) {
            banner = QStringLiteral("烧录成功");
            bannerBg = QStringLiteral("#ecfdf3");
            bannerFg = QStringLiteral("#067647");
            dot = QStringLiteral("#12b76a");
        } else if (m_task.state == TaskState::Failed) {
            banner = QStringLiteral("烧录失败");
            bannerBg = QStringLiteral("#fef3f2");
            bannerFg = QStringLiteral("#b42318");
            dot = QStringLiteral("#f04438");
        } else if (m_task.state == TaskState::Cancelled) {
            banner = QStringLiteral("已取消");
            bannerBg = QStringLiteral("#eef2f6");
            bannerFg = QStringLiteral("#344054");
            dot = QStringLiteral("#98a2b3");
        }
    }

    if (configBad) {
        const QString configError = m_tasks.config().configError().isEmpty()
            ? flashErrorText(FlashError::ConfigMissing)
            : m_tasks.config().configError();
        hint = hint.isEmpty() ? configError : hint + QLatin1Char('\n') + configError;
    }

    // 读回校验 / 写 FAT 都要求板子停在 Fastboot：没有 Fastboot 设备时灰显并提示，
    // 否则 uuu 会停在「Wait for Known USB Device」或等待回复，表现为卡死。
    if (!fbDevice && !flashing && !extracting && !utilityRunning
        && (mediaSupportsFat(media) || mediaSupportsCrcVerify(media))) {
        QString fbHint = QStringLiteral("读取分区 / 读回校验都需要板子停在 Fastboot");
        if (!protocol.isEmpty() && protocol != QStringLiteral("—"))
            fbHint += QStringLiteral("（当前协议：%1）").arg(protocol);
        fbHint += QStringLiteral("：先在串口确认出现 Fastboot: Normal，再点对应按钮。");
        hint = hint.isEmpty() ? fbHint : hint + QLatin1Char('\n') + fbHint;
    }

    if (auto state = findChild<QLabel*>(QStringLiteral("connectionState"))) {
        state->setText(devices.isEmpty() ? QStringLiteral("未连接")
            : fbDevice ? QStringLiteral("已连接 · 可更新文件") : QStringLiteral("已连接"));
        state->setStyleSheet(QStringLiteral("font-weight:600;color:%1;").arg(dot));
    }
    m_chip->setText(chip);
    m_protocol->setText(protocol);
    m_usb->setText(usb);
    // 提示区颜色跟随状态：正常信息灰、注意橙、错误才红，
    // 别把「已连接 2 台可烧录」这类正常信息也显示成红色（像报错）。
    QString hintFg = QStringLiteral("#667085");
    if (bannerFg == QLatin1String("#b42318"))
        hintFg = QStringLiteral("#b42318");
    else if (bannerFg == QLatin1String("#b54708"))
        hintFg = QStringLiteral("#b54708");
    m_hint->setStyleSheet(QStringLiteral("color:%1;font-weight:400;").arg(hintFg));
    m_hint->setText(hint);
    const bool imageOk = !mediaNeedsImage(media) || QFileInfo::exists(m_linuxEdit->text());
    const bool filesOk = QFileInfo::exists(m_bootEdit->text()) && imageOk;
    const QString where = mediaDisplayName(media);
    m_bootCheck->setText(QStringLiteral("已断电，从%1启动，串口能进入系统").arg(where));
    const ChipConfig chipCfg = activeChipConfig();
    const QString opName = currentOp();
    const QString scriptName = opName == QStringLiteral("fat")
        ? QStringLiteral("fat_write")
        : (!m_customScriptPath.isEmpty()
               ? QFileInfo(m_customScriptPath).fileName()
               : (!m_scriptChoice.isEmpty()
                      ? m_scriptChoice
                      : chipCfg.scripts.value(media, chipCfg.script)));
    const QString op = currentOp();
    QString kind = QStringLiteral("整机烧录");
    QString detail = QStringLiteral("写入启动文件与系统镜像到%1，覆盖目标介质。").arg(where);
    QString button = QStringLiteral("开始整机烧录");
    if (op == QStringLiteral("fat")) {
        kind = QStringLiteral("分区烧录");
        detail = QStringLiteral("写入文件到%1的 FAT 分区根目录。").arg(where);
        button = QStringLiteral("确认写入");
    } else if (!m_customScriptPath.isEmpty()) {
        kind = QStringLiteral("自定义脚本");
        detail = QStringLiteral("执行 %1。").arg(scriptName);
        button = QStringLiteral("按脚本烧录");
    } else if (!mediaNeedsImage(media)) {
        kind = QStringLiteral("启动文件");
        detail = QStringLiteral("仅写入启动文件到%1。").arg(where);
        button = QStringLiteral("烧录启动文件");
    }
    m_jobKind->setText(kind);
    m_jobDetail->setText(detail);
    m_jobScript->setText(m_customScriptPath.isEmpty()
        ? QStringLiteral("脚本 %1，由目标介质确定。")
              .arg(scriptName.isEmpty() ? QStringLiteral("—") : scriptName)
        : QStringLiteral("自定义脚本 %1").arg(scriptName));
    if (m_jobScriptView)
        m_jobScriptView->setPlainText(jobScriptText(scriptName, media));
    m_startBtn->setText(button);
    // 分区烧录的动作在「更新启动分区文件」面板里（读取板卡分区 / 确认写入）；
    // 底部的分区说明和开始按钮与它重复，分区烧录时隐藏，整卡烧录仍用这个大按钮。
    const bool fatMode = op == QStringLiteral("fat");
    m_jobKind->setVisible(false);
    m_jobDetail->setVisible(!fatMode);
    m_jobScript->setVisible(false);
    m_startBtn->setVisible(!fatMode);
    m_fatConfirmBtn->setVisible(fatMode);
    if (utilityRunning)
        m_progress->setValue(m_utilityPercent >= 0 ? m_utilityPercent : 0);
    QString step = banner;
    if (utilityRunning) {
        step = m_tasks.utilityTitle() + QStringLiteral("进行中");
        if (m_utilityPercent >= 0)
            step += QStringLiteral(" %1%").arg(m_utilityPercent);
        if (m_utilityClock.isValid())
            step += QStringLiteral("，已等待 %1s").arg(m_utilityClock.elapsed() / 1000);
        step += QStringLiteral("。");
        // 读回校验长时间没有任何进度：多半是板子不在 Fastboot，uuu 会一直等，不会自己报错。
        if (m_tasks.utilityTitle() == QStringLiteral("读回校验")
            && m_utilityPercent < 0 && m_utilityClock.isValid()
            && m_utilityClock.elapsed() > 15000)
            step += QStringLiteral("\n读回校验没有进度：确认板子停在 Fastboot（串口出现 Fastboot: Normal）后再重试。");
    }
    else if (extracting)
        step = QStringLiteral("正在解包。请勿关闭程序。");
    else if (toolMissing)
        step = QStringLiteral("未找到 uuu。请在菜单「UUU 路径」中指定。");
    else if (flashing)
        step = flashStageText(m_task.stage);
    else if (!flashing && m_holdResult && m_task.state == TaskState::Succeeded)
        step = QStringLiteral("烧录完成！请断电并将拨码切换回目标启动介质（%1）。").arg(where);
    else if (!flashing && m_holdResult && m_task.state == TaskState::Failed) {
        if (m_task.message.contains(QStringLiteral("失败步骤：")))
            step = QStringLiteral("烧录失败。\n%1").arg(m_task.message);
        else {
            const QString code = flashErrorText(m_task.errorCode);
            step = QStringLiteral("烧录失败（%1），请查看底部日志排查。")
                       .arg(code.isEmpty() ? QStringLiteral("未知") : code);
        }
    }
    else if (!flashing && m_holdResult && m_task.state == TaskState::Cancelled)
        step = QStringLiteral("已取消。设备仍处于串行下载时可执行「%1」。").arg(button);
    else if (devices.isEmpty())
        step = QStringLiteral("步骤 1：拨码置于串行下载，USB 接下载口，上电。");
    else if (ready.isEmpty())
        step = devices.first().protocol.compare(QStringLiteral("FB"), Qt::CaseInsensitive) == 0
            ? QStringLiteral("设备停在 Fastboot。断电后保持串行下载拨码并重新上电。")
            : QStringLiteral("当前设备不可烧录。见下方说明。");
    else if (m_versionMismatch)
        step = QStringLiteral("启动文件与系统镜像版本不一致。请重新选择镜像包。");
    else if (!filesOk)
        step = QStringLiteral("步骤 2：选择启动文件与系统镜像。");
    else if (ready.size() > 1)
        step = QStringLiteral("步骤 3：%1 台设备将写入同一镜像。执行「%2」。").arg(ready.size()).arg(button);
    else
        step = QStringLiteral("步骤 3：执行「%1」。").arg(button);

    if (currentOp() == QStringLiteral("fat") && !flashing && !detecting && !extracting && !utilityRunning) {
        if (devices.isEmpty())
            step = QStringLiteral("第 1 步：板卡拨到串行下载，上电并连接 USB，然后检测设备。");
        else if (!fbDevice)
            step = QFileInfo::exists(m_bootEdit->text())
                ? QStringLiteral("第 2 步：点击「准备板卡」，等待进入 Fastboot。")
                : QStringLiteral("第 2 步：选择适配板卡的启动文件，再点击「准备板卡」。");
        else if (!m_tasks.hasFatTable(media))
            step = QStringLiteral("第 3 步：选择 SD 或 eMMC，读取板卡分区。");
        else if (m_fatLocalPath.isEmpty())
            step = QStringLiteral("第 4 步：选择更新内容与文件。");
        else
            step = QStringLiteral("第 5 步：核对目标分区，点击「确认写入」。");
    }
    if (auto flow = findChild<QLabel*>(QStringLiteral("taskFlowHint"))) {
        QString stage;
        if (flashing || utilityRunning) stage = QStringLiteral("正在执行");
        else if (devices.isEmpty()) stage = QStringLiteral("连接板卡");
        else if (currentOp() == QStringLiteral("fat") && !fbDevice) stage = QStringLiteral("准备板卡");
        else if (currentOp() == QStringLiteral("fat") && !m_tasks.hasFatTable(media)) stage = QStringLiteral("读取分区");
        else if (currentOp() == QStringLiteral("fat") && m_fatLocalPath.isEmpty()) stage = QStringLiteral("选择文件");
        else if (currentOp() != QStringLiteral("fat") && !filesOk) stage = QStringLiteral("选择文件");
        else stage = QStringLiteral("确认目标");
        flow->setText(QStringLiteral("连接板卡 → 准备文件 → 确认目标 → 开始  |  当前：%1").arg(stage));
    }
    m_banner->setText(step);
    const bool isError = bannerFg == QLatin1String("#b42318");
    const QString statusBackground = isError ? bannerBg : QStringLiteral("#f8fafc");
    const QString statusForeground = isError ? bannerFg : QStringLiteral("#475467");
    m_banner->setStyleSheet(QStringLiteral(
        "background:%1;color:%2;border:1px solid %3;border-radius:5px;"
        "font-weight:400;font-size:12px;")
        .arg(statusBackground, statusForeground,
             isError ? QStringLiteral("#fecdca") : QStringLiteral("#e4e7ec")));
    // 首页只是功能入口：先不显示顶部标签和步骤横幅，点「开始」进入功能页后再显示。
    if (m_homeTab) {
        const bool home = m_tabs->currentWidget() == m_homeTab;
        m_tabs->tabBar()->setVisible(!home);
        m_banner->setVisible(!home || flashing || detecting || extracting || utilityRunning);
    }
    m_dot->setStyleSheet(QStringLiteral("background:%1;border-radius:5px;").arg(dot));

    // 分区烧录在 Fastboot 上跑；整卡烧录在串行下载上跑。
    const bool deviceOk = currentOp() == QStringLiteral("fat") ? fbDevice : !ready.isEmpty();
    m_startBtn->setEnabled(!flashing && !detecting && !extracting && !utilityRunning && !toolMissing
                          && !configBad && deviceOk && filesOk && !m_versionMismatch);
    if (m_enterBootloaderBtn) {
        const bool bootloaderOk = QFileInfo::exists(m_bootEdit->text());
        m_enterBootloaderBtn->setEnabled(!flashing && !detecting && !extracting
                                         && !utilityRunning && bootloaderOk);
        m_enterBootloaderBtn->setVisible(currentOp() == QStringLiteral("fat"));
        m_enterBootloaderStatus->setVisible(currentOp() == QStringLiteral("fat"));
        if (utilityRunning
            && m_tasks.utilityTitle() == QStringLiteral("进入 Bootloader"))
            m_enterBootloaderStatus->setText(QStringLiteral("正在进入 Bootloader…进入后可烧录分区。"));
        else if (fbDevice)
            m_enterBootloaderStatus->setText(QStringLiteral("板卡已进入 Fastboot，可以读取分区。"));
        else if (bootloaderOk)
            m_enterBootloaderStatus->setText(QStringLiteral("请先连接串行下载模式的板卡，再点击准备板卡。"));
        else
            m_enterBootloaderStatus->setText(QStringLiteral("先选启动文件（imx-boot-*）。"));
    }
    const bool startIsNext = m_startBtn->isEnabled();
    m_startBtn->setObjectName(startIsNext ? QStringLiteral("startButton") : QString());
    for (QWidget* button : {static_cast<QWidget*>(m_startBtn)}) {
        button->style()->unpolish(button);
        button->style()->polish(button);
    }
    // 读回校验比的文件：整卡烧录的比 wic，QSPI 比启动文件。
    const QString verifyTarget = mediaVerifyUsesImage(media) ? m_linuxEdit->text()
                                                            : m_bootEdit->text();
    m_verifyBtn->setEnabled(!flashing && !detecting && !extracting && !utilityRunning
                            && mediaSupportsCrcVerify(media) && fbDevice
                            && QFileInfo::exists(verifyTarget));
    if (m_autoVerify)
        m_autoVerify->setEnabled(!flashing && !utilityRunning);
    m_resetBtn->setEnabled(!flashing && !detecting && !extracting && !utilityRunning);

    if (m_presetFlashBtn) {
        bool presetOk = false;
        const int presetIndex = m_presetBox ? currentPresetIndex() : -1;
        if (presetIndex >= 0 && presetIndex < m_presets.size()) {
            presetOk = true;
            const ScriptPreset::Preset& preset = m_presets.at(presetIndex);
            for (int i = 0; i < preset.params.size(); ++i) {
                const ScriptPreset::Param& param = preset.params.at(i);
                if (param.editable && !ScriptPreset::isChoice(param)
                    && presetParamVisible(i) && presetParamText(i).isEmpty())
                    presetOk = false;
            }
            // `# @draft`：未真机验证的模板灰显、不可烧录。
            if (preset.draft)
                presetOk = false;
        }
        m_presetFlashBtn->setEnabled(!flashing && !detecting && !extracting && !utilityRunning
                                      && !toolMissing && presetOk);
        if (m_presetSaveBtn)
            m_presetSaveBtn->setEnabled(presetIndex >= 0);
        if (m_presetReloadBtn)
            m_presetReloadBtn->setEnabled(!flashing && !extracting && !utilityRunning);
        if (m_presetBox)
            m_presetBox->setEnabled(!flashing && !extracting);
    }
    if (m_fatReadBtn) {
        if (!mediaSupportsFat(media))
            m_fatStatus->setText(QStringLiteral("请选择 SD 或 eMMC 作为目标介质。"));
        else if (devices.isEmpty() && !detecting)
            m_fatStatus->setText(QStringLiteral("请连接板卡，拨到串行下载模式并检测设备。"));
        else if (devices.size() > 1)
            m_fatStatus->setText(QStringLiteral("检测到多台设备，请只连接要更新的板卡。"));
        else if (devices.size() == 1 && !fbDevice && !flashing && !detecting)
            m_fatStatus->setText(QStringLiteral(
                "已检测到板卡。请先加载适配的 U-Boot，让板卡进入 Fastboot，然后读取分区。"));
        m_fatReadBtn->setEnabled(!flashing && !detecting && !extracting && !utilityRunning
                                   && fbDevice);
        m_fatChooseBtn->setEnabled(!flashing && !detecting && !extracting && !utilityRunning);
        m_fatConfirmBtn->setEnabled(!flashing && !detecting && !extracting && !utilityRunning
                                    && fbDevice && m_tasks.hasFatTable(media)
                                    && !m_fatLocalPath.isEmpty());
    }
    if (m_fatDevice)
        m_fatDevice->setText(fbDevice ? QStringLiteral("USB %1").arg(devices.first().usbPath)
                                     : QStringLiteral("—"));
    if (m_fatMedia)
        m_fatMedia->setText(mediaDisplayName(media));
    // 更新启动分区文件只在选中「分区烧录」时显示。
    if (m_fatBox)
        m_fatBox->setVisible(currentOp() == QStringLiteral("fat"));
}

void MainWindow::closeEvent(QCloseEvent* event)
{
    if (m_tasks.isFlashing()) {
        event->ignore();
        m_tasks.beginQuit();
        return;
    }
    event->accept();
}
