#include "task/ReleaseStore.h"
#include <QCryptographicHash>
#include <QDirIterator>
#include <QJsonDocument>
#include <QRandomGenerator>
#include <QRegularExpression>
#include <QSettings>
#include <QStandardPaths>
#include <QTemporaryDir>
#include <memory>

namespace ReleaseStore {
const QString manifest = QStringLiteral("release.json");

bool validId(const QString& id)
{
    static const QRegularExpression pattern(QStringLiteral("^[A-Za-z0-9][A-Za-z0-9._-]{0,79}$"));
    return pattern.match(id).hasMatch() && !id.endsWith('.');
}

QJsonObject readManifest(const QDir& dir)
{
    QFile file(dir.filePath(manifest));
    if (!file.open(QIODevice::ReadOnly) || file.size() > 4 * 1024 * 1024)
        return {};
    return QJsonDocument::fromJson(file.readAll()).object();
}

// Enumerate actual files instead of accepting paths supplied by a remote manifest.
QString transfer(const QString& source, const QString& root, QJsonObject meta, bool publish, bool verifyOnly)
{
    QDir src(source);
    const QString id = meta.value("id").toString();
    const QString entry = meta.value("entry").toString();
    if (!validId(id) || meta.value("board").toString().isEmpty() || meta.value("media").toString().isEmpty()
        || entry != QFileInfo(entry).fileName()
        || !(entry.endsWith(".lst", Qt::CaseInsensitive) || entry.endsWith(".uuu", Qt::CaseInsensitive))
        || !QFileInfo(src.filePath(entry)).isFile() || !src.exists())
        return QStringLiteral("版本标识、入口脚本或目录无效。");
    QFile entryFile(src.filePath(entry));
    if (!entryFile.open(QIODevice::ReadOnly) || entryFile.size() > 4 * 1024 * 1024)
        return QStringLiteral("无法读取入口脚本，或脚本超过 4 MiB。");
    const QRegularExpression externalPath(
        QStringLiteral(R"rx((?:[A-Za-z]:[/\\]|\\\\[^\\]|(?:^|[\s"'/\\])\.\.[/\\]))rx"));
    // Common UUU host inputs: SDP/FB download -f and the final operand of FB: flash.
    const QRegularExpression fileOption(QStringLiteral(R"rx(\s-f\s+(?:"([^"]+)"|(\S+)))rx"));
    const QRegularExpression flashOperand(QStringLiteral(R"rx(^FB:\s*flash\s+.*\s+(?:"([^"]+)"|([^"\s]+))\s*$)rx"),
        QRegularExpression::CaseInsensitiveOption);
    while (!entryFile.atEnd()) {
        const QString line = QString::fromUtf8(entryFile.readLine()).trimmed();
        if (line.isEmpty() || line.startsWith('#'))
            continue;
        if (line.contains(externalPath))
            return QStringLiteral("脚本包含外部路径，请将文件放进配方目录并改用相对路径：") + line;
        auto match = fileOption.match(line);
        if (!match.hasMatch())
            match = flashOperand.match(line);
        if (match.hasMatch()) {
            const QString name = match.captured(1).isEmpty() ? match.captured(2) : match.captured(1);
            if (QDir::isAbsolutePath(name) || !QFileInfo(src.filePath(name)).isFile())
                return QStringLiteral("脚本引用的文件未包含在配方目录：") + name;
        }
    }
    entryFile.close();
    const QString dest = QDir(root).filePath(id);
    if (!verifyOnly && QFileInfo::exists(dest))
        return QStringLiteral("该版本已经存在，请选择新版本或使用本地副本。");
    if (!QDir().mkpath(root))
        return QStringLiteral("无法写入目标目录，请检查共享权限。");
    // Use a sibling temporary directory so rename publishes the whole version atomically.
    std::unique_ptr<QTemporaryDir> staging;
    if (!verifyOnly) {
        const QString relative = src.relativeFilePath(QFileInfo(root).canonicalFilePath());
        if (relative == "." || (!relative.startsWith("../") && !QDir::isAbsolutePath(relative)))
            return QStringLiteral("版本库必须位于待发布文件夹之外。");
        staging = std::make_unique<QTemporaryDir>(QDir(root).filePath(".incoming-XXXXXX"));
        if (!staging->isValid())
            return QStringLiteral("无法创建临时目录。");
    }
    QJsonObject hashes;
    QDirIterator it(source, QDir::AllEntries | QDir::Hidden | QDir::System | QDir::NoDotAndDotDot,
        QDirIterator::Subdirectories);
    while (it.hasNext()) {
        it.next();
        const QFileInfo info = it.fileInfo();
        if (info.isSymLink() || info.isJunction())
            return QStringLiteral("请移除链接或联接目录：") + info.fileName();
        if (info.isDir())
            continue;
        const QString name = src.relativeFilePath(info.absoluteFilePath());
        if (!publish && name == manifest)
            continue;
        if (name.compare(manifest, Qt::CaseInsensitive) == 0)
            return QStringLiteral("release.json 为保留文件名。");
        QFile in(info.absoluteFilePath()), out;
        if (!in.open(QIODevice::ReadOnly))
            return in.errorString();
        if (staging) {
            out.setFileName(QDir(staging->path()).filePath(name));
            if (!QDir().mkpath(QFileInfo(out).absolutePath()) || !out.open(QIODevice::WriteOnly))
                return out.errorString();
        }
        QCryptographicHash hash(QCryptographicHash::Sha256);
        QByteArray chunk(1024 * 1024, Qt::Uninitialized);
        qint64 n;
        while ((n = in.read(chunk.data(), chunk.size())) > 0) {
            hash.addData(QByteArrayView(chunk.constData(), n));
            if (staging && out.write(chunk.constData(), n) != n)
                return out.errorString();
        }
        if (n < 0)
            return in.errorString();
        if (staging && !out.flush())
            return out.errorString();
        hashes.insert(name, QString::fromLatin1(hash.result().toHex()));
    }
    if (!publish && hashes != meta.value("files").toObject())
        return QStringLiteral("校验失败：文件缺失、被修改或有额外文件。");
    if (verifyOnly)
        return {};
    meta.insert("files", hashes);
    QFile file(QDir(staging->path()).filePath(manifest));
    const QByteArray json = QJsonDocument(meta).toJson();
    if (!file.open(QIODevice::WriteOnly) || file.write(json) != json.size() || !file.flush())
        return file.errorString();
    file.close();
    if (!QDir().rename(staging->path(), dest))
        return QStringLiteral("保存失败：版本已存在或目录不可写。");
    staging->setAutoRemove(false);
    return {};
}

QString defaultRoot()
{
    QSettings settings;
    QString path = settings.value("release/share").toString().trimmed();
    if (path.isEmpty()) {
        path = QDir(QStandardPaths::writableLocation(QStandardPaths::AppLocalDataLocation)).filePath("share");
        QDir().mkpath(path);
        settings.setValue("release/share", path);
        ensureSample(path);
    }
    return path;
}

QString defaultToken()
{
    QSettings settings;
    QString token = settings.value("release/token").toString().trimmed();
    if (token.isEmpty()) {
        QByteArray bytes(32, 0);
        for (auto& byte : bytes)
            byte = char(QRandomGenerator::system()->generate() & 255);
        token = QString::fromLatin1(bytes.toHex());
        settings.setValue("release/token", token);
    }
    return token;
}

void ensureSample(const QString& root)
{
    QDir dir(root);
    for (const QString& id : dir.entryList(QDir::Dirs | QDir::NoDotAndDotDot)) {
        if (validId(id) && readManifest(QDir(dir.filePath(id))).value("id").toString() == id)
            return;
    }
    if (!QDir().mkpath(root))
        return;
    const QString target = QDir(root).filePath("sample-release");
    if (QFileInfo::exists(target))
        return;
    QTemporaryDir staging(QDir(root).filePath(".sample-XXXXXX"));
    if (!staging.isValid())
        return;
    const QByteArray script =
        "uuu_version 1.5.165\n"
        "\n"
        "# 内置示例：仅演示下载与校验流程，不执行实际烧录。\n"
        "FB: ucmd mmc list\n"
        "FB: done\n";
    const QByteArray readme =
        "这是一个内置示例版本，用来演示「获取烧录版本」和「API 下载」的完整流程。\n"
        "它不会执行任何实际烧录；正式使用时请发布自己的版本。\n";
    QJsonObject files;
    auto write = [&](const QString& name, const QByteArray& data) {
        QFile file(QDir(staging.path()).filePath(name));
        if (!file.open(QIODevice::WriteOnly) || file.write(data) != data.size() || !file.flush())
            return false;
        files.insert(name, QString::fromLatin1(QCryptographicHash::hash(data, QCryptographicHash::Sha256).toHex()));
        return true;
    };
    if (!write(QStringLiteral("example.uuu"), script) || !write(QStringLiteral("README.txt"), readme))
        return;
    QJsonObject meta;
    meta.insert("id", QStringLiteral("sample-release"));
    meta.insert("board", QStringLiteral("示例"));
    meta.insert("media", QStringLiteral("示例"));
    meta.insert("entry", QStringLiteral("example.uuu"));
    meta.insert("notes", QStringLiteral("内置示例，不执行实际烧录。"));
    meta.insert("files", files);
    QFile manifestFile(QDir(staging.path()).filePath(manifest));
    const QByteArray json = QJsonDocument(meta).toJson();
    if (!manifestFile.open(QIODevice::WriteOnly) || manifestFile.write(json) != json.size()
        || !manifestFile.flush())
        return;
    manifestFile.close();
    if (!QDir().rename(staging.path(), target))
        return;
    staging.setAutoRemove(false);
}
}
