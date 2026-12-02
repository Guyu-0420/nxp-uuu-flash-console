#pragma once

#include "api/FlashApiServer.h"
#include "config/AppConfig.h"
#include "config/FlashPreset.h"
#include "gui/DropZone.h"
#include "task/BspExtractor.h"
#include "task/TaskManager.h"
#include "uuu/ScriptPreset.h"
#include "serial/SerialConsole.h"

#include <QCloseEvent>
#include <QAction>
#include <QComboBox>
#include <QGroupBox>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QMainWindow>
#include <QTextEdit>
#include <QNetworkAccessManager>
#include <QPlainTextEdit>
#include <QProgressBar>
#include <QPushButton>
#include <QStandardItemModel>
#include <QCheckBox>
#include <QFormLayout>
#include <QTabWidget>
#include <QElapsedTimer>
#include <QTimer>
#include <QVector>

class QScrollArea;
class QToolButton;

class MainWindow : public QMainWindow {
    Q_OBJECT
public:
    explicit MainWindow(QWidget* parent = nullptr);

protected:
    void closeEvent(QCloseEvent* event) override;

private:
    struct FlashDiagnostic {
        QToolButton* toggle = nullptr;
        QWidget* panel = nullptr;
    };

    void buildUi();
    void openFlashDiagnostic(const FlashDiagnostic& diagnostic);
    void scrollToFlashDiagnostic(QWidget* panel);
    void loadSettings();
    void saveFiles();
    void detect();
    void startFlash();
    // 进入 Bootloader：uuu -b spl，不写存储。
    void enterBootloader();
    bool confirmMixedChips();
    void startVerify();
    void maybeAutoVerify();
    void reloadPresets();
    void onPresetChanged(int index);
    void rebuildPresetParams();
    void updatePresetPreview();
    void onPresetFormChanged();
    void flashPreset();
    void savePresetScript();
    void importPresetScript();
    void sendManualCommand();
    void refreshSerialPorts();
    void toggleSerial();
    void onSerialReceived(const QString& text);
    void sendSerial();
    void exportSerial();
    void updateSerialHint();
    void updateSerialStateLabel();
    void autoOpenLoginPort();
    void updatePresetDipHint();
    void refreshSerialBoards();
    void onSerialBoardChanged(int index);
    BoardProfile serialBoard();
    QMap<QString, QString> presetValues() const;
    QString presetParamText(int index) const;
    bool presetParamVisible(int index) const;
    void updatePresetParamVisibility();
    QString presetDir() const;
    void onFatChooseFile();
    void onFatConfirm();
    void onFatFileChosen(const QString& path);
    void refreshFatPartitions();
    void onPartitionsChanged();
    QString fatTargetName();
    QString serialPartitionText() const;
    void writeFat(const QString& path, const QString& partitionId, const QString& targetName);
    void onScriptChanged(int index);
    void chooseCustomScript();
    void showScriptContents();
    void openScriptDoc();
    void updateScriptBox();
    QString currentMedia() const;
    // 当前烧录方式：all（整卡烧录）/ fat（分区烧录，写 FAT 分区文件）。
    QString currentOp() const;
    QString fatDeviceVar() const;
    QString fatPartsKey() const;
    QString jobScriptText(const QString& scriptName, const QString& media) const;
    QString loginPortByIndex(const BoardProfile& board) const;
    void chooseBootloader();
    void chooseLinux();
    void chooseUuu();
    void downloadUuu();
    void exportLog();
    void openHistory();
    void chooseDataDir();
    void goMaskrom();
    void openDownloadPage();
    void openGettingStarted();
    void showGuide(int index);
    void showGuideTopic(const QString& title);
    void openGuideTarget();
    void chooseZip();
    void importConfig();
    void exportConfig();
    void applyPreset(const FlashPreset::Data& data, const QString& path);
    QString findFileByName(const QString& name);
    void pickLocalFile(bool bootloader);
    void applyLocalFile(const QString& path);
    void applyLocalDir(const QString& dirPath);
    void runZipExtract(const QString& zipPath);
    void updateBoards();
    void updateStageTitles();
    void onExtractFinished(bool ok, const QString& message);
    void about();
    void onTask(const TaskRecord& task);
    void onLog(const QString& taskId, const QString& text);
    void onUtility(const QString& title, bool ok, const QString& message);
    QString utilityFixHint(const QString& message) const;
    void updateUi();
    void updateStages(TaskStage stage, TaskState state);
    void resetTaskPanel();  // 换板/设备变化时清空上一块板的任务状态
    void updateResult(const TaskRecord& task);
    void updateSdInfo();
    ChipConfig activeChipConfig();
    BoardProfile activeBoard();
    QStringList downloadedZips();
    QString pickImageFileDialog(const QString& title, const QString& dir, const QString& filter,
                                const QString& preselect);
    // 打开文件对话框的起始目录：当前值所在目录 → 「下载」→ 上次目录 → 主目录。
    QString browseStartDir(const QString& current);
    // 预设下拉当前选中的预设下标（下拉里有分组标题行，不能用 currentIndex）。
    int currentPresetIndex() const;

    TaskManager m_tasks;
    FlashApiServer* m_api = nullptr;
    TaskRecord m_task;
    bool m_holdResult = false;
    bool m_wasFlashing = false;

    QLabel* m_banner = nullptr;
    QWidget* m_homeTab = nullptr;   // 首页：仅功能入口，不显示顶部步骤横幅
    QLabel* m_dot = nullptr;
    QLabel* m_chip = nullptr;
    QLabel* m_protocol = nullptr;
    QLabel* m_usb = nullptr;
    QLabel* m_hint = nullptr;
    QPushButton* m_detectBtn = nullptr;

    QLineEdit* m_bootEdit = nullptr;
    QLineEdit* m_linuxEdit = nullptr;
    QLabel* m_bootName = nullptr;
    QLabel* m_linuxName = nullptr;
    QLabel* m_bootMissing = nullptr;
    QLabel* m_linuxMissing = nullptr;
    QPushButton* m_bootBrowse = nullptr;
    QPushButton* m_linuxBrowse = nullptr;
    QComboBox* m_boardBox = nullptr;
    QComboBox* m_mediaBox = nullptr;
    QComboBox* m_scriptBox = nullptr;
    QPushButton* m_scriptUploadBtn = nullptr;
    QPushButton* m_scriptShowBtn = nullptr;
    QLabel* m_scriptHint = nullptr;
    QString m_scriptChoice;      // 选中的内置脚本名；空 = 跟随介质默认
    QString m_customScriptPath;   // 自定义 .lst 脚本路径；非空时优先
    QString m_scriptKey;
    QComboBox* m_fatPartBox = nullptr;
    QLabel* m_fatStatus = nullptr;
    QLabel* m_fatDevice = nullptr;
    QLabel* m_fatMedia = nullptr;
    QPushButton* m_fatReadBtn = nullptr;
    QPushButton* m_fatConfirmBtn = nullptr;
    QToolButton* m_fatKernelBtn = nullptr;
    QToolButton* m_fatDtbBtn = nullptr;
    QToolButton* m_fatOtherBtn = nullptr;
    QLabel* m_fatLocalLabel = nullptr;
    QPushButton* m_fatChooseBtn = nullptr;
    QString m_fatLocalPath;   // 本地文件（选好待写入）
    // 步骤 1：进入 Bootloader（不写存储）。
    QPushButton* m_enterBootloaderBtn = nullptr;
    QLabel* m_enterBootloaderStatus = nullptr;
    // 步骤 2：选择烧录方式（整卡 / Bootloader / FAT）。
    QComboBox* m_opBox = nullptr;
    QGroupBox* m_fatBox = nullptr;   // 更新启动分区文件（仅分区烧录时显示）
    void flashSelectedScript(const QString& path, const QString& media);
    QString m_partsKey;
    QString m_lastDeviceKey;  // 上次检测到的设备指纹；变化时重置任务面板
    QPushButton* m_importBtn = nullptr;
    QPushButton* m_exportBtn = nullptr;
    QLabel* m_versionHint = nullptr;

    QLabel* m_jobKind = nullptr;
    QLabel* m_jobDetail = nullptr;
    QLabel* m_jobScript = nullptr;
    QPlainTextEdit* m_jobScriptView = nullptr;
    QPushButton* m_startBtn = nullptr;
    QPushButton* m_cancelBtn = nullptr;
    QVector<QLabel*> m_steps;
    QStringList m_stageTitles;
    QProgressBar* m_progress = nullptr;
    QLabel* m_result = nullptr;
    QLabel* m_sdInfo = nullptr;
    QCheckBox* m_bootCheck = nullptr;
    QCheckBox* m_autoVerify = nullptr;
    QWidget* m_presetTab = nullptr;
    QComboBox* m_presetBox = nullptr;
    QLabel* m_presetDipHint = nullptr;  // 定制脚本页的拨码提示行
    QStandardItemModel* m_presetModel = nullptr;  // 预设下拉（带分组标题行）
    QPushButton* m_presetReloadBtn = nullptr;
    QFormLayout* m_presetParamForm = nullptr;
    QVector<QLineEdit*> m_presetEdits;
    QVector<QComboBox*> m_presetCombos;
    QVector<QWidget*> m_presetFields;
    QVector<ScriptPreset::Preset> m_presets;
    QPlainTextEdit* m_presetPreview = nullptr;
    QLabel* m_presetEditedLabel = nullptr;
    bool m_presetEdited = false;   // 预览区被手动编辑过
    bool m_updatingPreview = false; // 程序写预览，不算手动编辑
    QPushButton* m_presetFlashBtn = nullptr;
    QPushButton* m_presetSaveBtn = nullptr;
    QPushButton* m_presetImportBtn = nullptr;
    QLineEdit* m_manualEdit = nullptr;
    QPushButton* m_manualSendBtn = nullptr;
    QPushButton* m_verifyBtn = nullptr;
    QPushButton* m_resetBtn = nullptr;
    QLabel* m_utilityResult = nullptr;
    int m_utilityPercent = -1;        // utility 进度百分比（-1 = 未知）
    QTimer* m_utilityTimer = nullptr;  // utility 运行时每秒刷新一次状态
    QElapsedTimer m_utilityClock;      // utility 已运行时间

    QPlainTextEdit* m_log = nullptr;
    QTabWidget* m_tabs = nullptr;
    QWidget* m_flashTab = nullptr;
    QScrollArea* m_flashScroll = nullptr;
    FlashDiagnostic m_serialDiagnostic;
    FlashDiagnostic m_outputDiagnostic;
    QWidget* m_guideTab = nullptr;
    SerialConsole m_serial;
    QComboBox* m_serialPortBox = nullptr;
    QComboBox* m_serialBoardBox = nullptr;
    QStandardItemModel* m_serialBoardModel = nullptr;  // 串口页板型下拉（带芯片分组标题行）
    QVector<SerialConsole::SerialPortEntry> m_serialPorts;  // 下拉里当前列出的端口，供提示与确认用
    QComboBox* m_serialBaudBox = nullptr;
    QPushButton* m_serialRefreshBtn = nullptr;
    QPushButton* m_serialOpenBtn = nullptr;
    QLabel* m_serialStatus = nullptr;
    QLabel* m_serialHint = nullptr;
    QLabel* m_serialStateLabel = nullptr;   // 板子状态（从串口输出识别）
    QString m_serialText;   // 调试串口累积文本（滚动保留最后 32 KB），用于解析板端分区表
    SerialConsole::BoardState m_serialBoardState = SerialConsole::BoardState::Unknown;
    SerialConsole::BootMedium m_serialMedium = SerialConsole::BootMedium::Unknown;
    QPlainTextEdit* m_serialView = nullptr;
    QLineEdit* m_serialSendEdit = nullptr;
    QComboBox* m_serialEndBox = nullptr;
    QPushButton* m_serialSendBtn = nullptr;
    QListWidget* m_guideList = nullptr;
    QGroupBox* m_guideCard = nullptr;
    QTextEdit* m_guideHow = nullptr;
    QPushButton* m_guideGo = nullptr;
    int m_guideTarget = 0;
    QNetworkAccessManager m_network;
    QNetworkReply* m_downloadReply = nullptr;
    QString m_downloadPath;

    BspExtractor m_extractor;
    QString m_extractDir;
    QStringList m_extractMembers;
    QString m_boardChip;
    QString m_extractZip;
    QTimer* m_extractTimer = nullptr;
    QTimer* m_autoDetectTimer = nullptr;
    QDateTime m_extractStart;
    bool m_versionMismatch = false;
};
