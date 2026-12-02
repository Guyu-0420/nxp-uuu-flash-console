#include "gui/ReleasePanel.h"
#include "task/TaskManager.h"
#include <QtConcurrent>
#include "task/ReleaseStore.h"
#include <QFutureWatcher>
#include <QCryptographicHash>
#include <QDirIterator>
#include <QFileDialog>
#include <QFormLayout>
#include <QInputDialog>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLabel>
#include <QLineEdit>
#include <QComboBox>
#include <QMessageBox>
#include <QPushButton>
#include <QRegularExpression>
#include <QSettings>
#include <QStandardPaths>
#include <QTemporaryDir>
#include <QVBoxLayout>

using ReleaseStore::readManifest;
using ReleaseStore::transfer;
using ReleaseStore::validId;

QWidget* createReleasePanel(TaskManager& tasks, QWidget* parent, std::function<ReleaseRecipe()> currentRecipe)
{
    auto panel = new QWidget(parent);
    auto layout = new QVBoxLayout(panel);
    auto guide = new QLabel(QStringLiteral(
        "中心机：在「定制脚本」选好参数后，可直接发布当前预设和文件。手动编辑脚本时，将调通的 .lst / .uuu "
        "及全部依赖放在专用文件夹，脚本使用相对路径。"
        "在 Windows 共享另一个目录作为版本库，给发布者写入权限、工位读取权限。选择版本库后点击发布。\n"
        "工位：填写中心共享路径（例如 \\\\中心机\\FlashReleases），刷新列表，下载并校验版本。"
        "断网后仍可选本地版本，检测 USB 并确认烧录。每台工位都需要本地 UUU 和 USB 驱动。\n"
        "内网条件：两端能访问同一文件共享，Windows 防火墙允许专用网络的 SMB（TCP 445）。"
        "可先用资源管理器验证访问权限。本机烧录 API 继续使用 127.0.0.1。"));
    guide->setWordWrap(true);
    layout->addWidget(guide);
    auto root = new QLineEdit(QSettings().value("release/share").toString());
    auto browse = new QPushButton(QStringLiteral("选择版本库目录"));
    auto refresh = new QPushButton(QStringLiteral("刷新中心版本"));
    auto publish = new QPushButton(QStringLiteral("发布脚本和整个配套文件夹…"));
    auto publishPreset = new QPushButton(QStringLiteral("发布当前定制脚本和镜像…"));
    auto online = new QComboBox;
    auto offline = new QComboBox;
    auto fetch = new QPushButton(QStringLiteral("下载到本机并校验"));
    auto burn = new QPushButton(QStringLiteral("校验本地版本并选择 USB 烧录"));
    auto status = new QLabel;
    status->setWordWrap(true);
    auto form = new QFormLayout;
    form->addRow(QStringLiteral("中心共享路径"), root);
    form->addRow(browse, refresh);
    form->addRow(QStringLiteral("中心机"), publishPreset);
    form->addRow(QString(), publish);
    form->addRow(QStringLiteral("中心版本"), online);
    form->addRow(QString(), fetch);
    form->addRow(QStringLiteral("本地版本"), offline);
    form->addRow(QString(), burn);
    auto role = new QComboBox;
    role->addItem(QStringLiteral("中心机：发布版本"));
    role->addItem(QStringLiteral("工位：下载并烧录"));
    layout->addWidget(role);
    layout->addLayout(form);
    layout->addWidget(status);
    layout->addStretch();
    const QString cache
        = QDir(QStandardPaths::writableLocation(QStandardPaths::AppLocalDataLocation)).filePath("releases");
    auto list = [](QComboBox* box, const QString& path) {
        box->clear();
        if (path.trimmed().isEmpty())
            return;
        QDir dir(path);
        for (const QString& id : dir.entryList(QDir::Dirs | QDir::NoDotAndDotDot, QDir::Name)) {
            if (!validId(id))
                continue;
            const auto meta = readManifest(QDir(dir.filePath(id)));
            if (meta.value("id").toString() == id) {
                QString label
                    = id + "    " + meta.value("board").toString() + " / " + meta.value("media").toString();
                const QString note = meta.value("notes").toString();
                if (!note.isEmpty())
                    label += QStringLiteral("    ") + note;
                box->addItem(label, id);
            }
        }
    };
    list(offline, cache);
    auto localRefresh = new QPushButton(QStringLiteral("刷新本地版本"));
    form->insertRow(form->rowCount() - 1, QString(), localRefresh);
    QObject::connect(localRefresh, &QPushButton::clicked, panel, [=] { list(offline, cache); });
    auto showRole = [=] {
        const bool center = role->currentIndex() == 0;
        form->setRowVisible(publishPreset, center);
        form->setRowVisible(publish, center);
        form->setRowVisible(online, !center);
        form->setRowVisible(fetch, !center);
        form->setRowVisible(offline, !center);
        form->setRowVisible(localRefresh, !center);
        form->setRowVisible(burn, !center);
        guide->setText(center
            ? QStringLiteral("中心机：选择版本库目录，调试脚本后发布版本。")
            : QStringLiteral("工位：填写共享路径并刷新版本，下载后选择本地版本和 USB 烧录。API 下载请打开「API 下载」页面。"));
    };
    QObject::connect(role, &QComboBox::currentIndexChanged, panel, showRole);
    showRole();
    auto reload = [=] {
        const QString path = root->text().trimmed();
        QSettings().setValue("release/share", path);
        list(online, path);
        status->setText(online->count() ? QStringLiteral("已读取中心版本。")
                                        : QStringLiteral("没有可见版本。请检查路径、权限或先发布版本。"));
    };
    QObject::connect(refresh, &QPushButton::clicked, panel, reload);
    QObject::connect(root, &QLineEdit::textChanged, online, &QComboBox::clear);
    QObject::connect(browse, &QPushButton::clicked, panel, [=] {
        const auto path = QFileDialog::getExistingDirectory(panel, QStringLiteral("中心共享目录"), root->text());
        if (!path.isEmpty()) {
            root->setText(path);
            reload();
        }
    });
    using Action = std::function<void()>;
    auto run = [=](QString src, QString dst, QJsonObject meta, bool publishing, bool checking, Action done,
                   ReleaseRecipe recipe = {}) {
        status->setText(QStringLiteral("正在处理文件并计算 SHA-256，请稍候…"));
        panel->setEnabled(false);
        auto watcher = new QFutureWatcher<QString>(panel);
        QObject::connect(watcher, &QFutureWatcher<QString>::finished, panel, [=] {
            const QString error = watcher->result();
            watcher->deleteLater();
            panel->setEnabled(true);
            status->setText(error.isEmpty() ? QStringLiteral("文件校验完成。") : error);
            if (error.isEmpty())
                done();
        });
        watcher->setFuture(QtConcurrent::run([=] {
            if (recipe.script.isEmpty())
                return transfer(src, dst, meta, publishing, checking);
            QTemporaryDir temp;
            if (!temp.isValid())
                return QStringLiteral("无法创建本地临时目录。");
            QDir dir(temp.path());
            for (auto it = recipe.files.cbegin(); it != recipe.files.cend(); ++it) {
                const QString target = dir.filePath(it.key());
                if (!QDir().mkpath(QFileInfo(target).absolutePath()) || !QFile::copy(it.value(), target))
                    return QStringLiteral("复制镜像失败，请检查空间和文件权限：") + it.value();
            }
            QFile script(dir.filePath(meta.value("entry").toString()));
            const QByteArray bytes = recipe.script.toUtf8();
            if (!script.open(QIODevice::WriteOnly) || script.write(bytes) != bytes.size() || !script.flush())
                return script.errorString();
            script.close();
            return transfer(dir.absolutePath(), dst, meta, true, false);
        }));
    };
    auto publishVersion = [=, &tasks](bool fromPreset) {
        if (root->text().trimmed().isEmpty() || !QDir(root->text()).exists()) {
            status->setText(QStringLiteral("先选择已存在的中心共享目录。"));
            return;
        }
        ReleaseRecipe recipe;
        if (fromPreset) {
            recipe = currentRecipe();
            if (!recipe.error.isEmpty() || recipe.script.trimmed().isEmpty()) {
                status->setText(recipe.error.isEmpty() ? QStringLiteral("脚本为空。") : recipe.error);
                return;
            }
        }
        const QString script = fromPreset ? QStringLiteral("flash.lst")
                                          : QFileDialog::getOpenFileName(panel,
                                                QStringLiteral("选择专用配方目录内的入口脚本"), {}, "*.lst *.uuu");
        if (script.isEmpty())
            return;
        const QString id = QInputDialog::getText(panel, QStringLiteral("发布版本"),
            QStringLiteral("唯一版本名，如 imx93-emmc-1.2.0（英文、数字、点、下划线、短横线）"));
        if (id.isEmpty())
            return;
        if (!validId(id)) {
            status->setText(QStringLiteral("版本名格式无效。"));
            return;
        }
        bool accepted = false;
        const QString notes = QInputDialog::getText(panel, QStringLiteral("版本说明"),
            QStringLiteral("这次发布改了什么？（可留空）"), QLineEdit::Normal, {}, &accepted);
        if (!accepted)
            return;
        const QString board = tasks.config().boardId(),
                      media = fromPreset ? recipe.media : tasks.config().mediaId();
        if (QMessageBox::question(panel, QStringLiteral("确认发布"),
                QStringLiteral("版本 %1，板型 %2，介质 %3。将发布以下内容：\n%4\n请确认这是已测试的独立配方目录。")
                    .arg(id, board, media,
                        fromPreset ? QStringLiteral("当前脚本与 %1 个文件参数").arg(recipe.files.size())
                                   : QFileInfo(script).absolutePath() + QStringLiteral("（整个目录）")),
                QMessageBox::Yes | QMessageBox::No, QMessageBox::No)
            != QMessageBox::Yes)
            return;
        run(QFileInfo(script).absolutePath(), root->text(),
            QJsonObject { { "id", id }, { "entry", QFileInfo(script).fileName() }, { "notes", notes },
                { "board", board }, { "media", media } },
            true, false, reload, recipe);
    };
    QObject::connect(publishPreset, &QPushButton::clicked, panel, [=] { publishVersion(true); });
    QObject::connect(publish, &QPushButton::clicked, panel, [=] { publishVersion(false); });
    QObject::connect(fetch, &QPushButton::clicked, panel, [=] {
        const auto id = online->currentData().toString();
        if (id.isEmpty())
            return;
        const QDir src(QDir(root->text()).filePath(id));
        auto meta = readManifest(src);
        if (meta.value("id").toString() != id) {
            status->setText(QStringLiteral("版本清单已变化，请刷新。"));
            return;
        }
        run(src.absolutePath(), cache, meta, false, false, [=] {
            list(offline, cache);
            offline->setCurrentIndex(offline->findData(id));
        });
    });
    QObject::connect(burn, &QPushButton::clicked, panel, [=, &tasks] {
        const QString id = offline->currentData().toString();
        if (id.isEmpty())
            return;
        const QDir src(QDir(cache).filePath(id));
        const auto meta = readManifest(src);
        if (meta.value("id").toString() != id) {
            status->setText(QStringLiteral("本地版本清单无效。"));
            return;
        }
        run(src.absolutePath(), cache, meta, false, true, [=, &tasks] {
            if (meta.value("board").toString() != tasks.config().boardId()
                || meta.value("media").toString() != tasks.config().mediaId()) {
                status->setText(QStringLiteral("请在烧录页选择此版本的板型和介质，再执行。"));
                return;
            }
            QStringList ports;
            for (const auto& dev : tasks.devices())
                if (tasks.isScriptTarget(dev) && !dev.usbPath.isEmpty())
                    ports << dev.usbPath;
            if (ports.isEmpty()) {
                tasks.detect();
                status->setText(QStringLiteral("正在检测 USB，连接板卡后请重试。"));
                return;
            }
            bool ok = false;
            auto port = QInputDialog::getItem(panel, QStringLiteral("确认本地烧录"),
                QStringLiteral("版本 %1 将写入以下 USB 设备").arg(id), ports, 0, false, &ok);
            if (ok)
                status->setText(tasks.flashSelectedScript(
                    src.filePath(meta.value("entry").toString()), meta.value("media").toString(), port, id));
        });
    });
    return panel;
}
