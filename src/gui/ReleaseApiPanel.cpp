#include "gui/ReleaseApiPanel.h"
#include "api/ReleaseHttpServer.h"
#include "task/ReleaseStore.h"
#include <QClipboard>
#include <QPointer>
#include <QComboBox>
#include <QCryptographicHash>
#include <QDir>
#include <QEventLoop>
#include <QFile>
#include <QFileDialog>
#include <QFormLayout>
#include <QFutureWatcher>
#include <QGuiApplication>
#include <QHostAddress>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLabel>
#include <QLineEdit>
#include <QNetworkAccessManager>
#include <QNetworkInterface>
#include <QNetworkReply>
#include <QPushButton>
#include <QRandomGenerator>
#include <QSettings>
#include <QStandardPaths>
#include <QTimer>
#include <QUrl>
#include <QVBoxLayout>
#include <QtConcurrent>

namespace {
struct Result { QString error; QJsonArray releases; };
QByteArray request(QNetworkAccessManager& net, const QUrl& url, const QByteArray& token,
                   QFile* target, QString* error,
                   const std::function<void(qint64, qint64)>& progress)
{
    QNetworkRequest req(url);
    req.setAttribute(QNetworkRequest::RedirectPolicyAttribute, QNetworkRequest::ManualRedirectPolicy);
    req.setRawHeader("Authorization", "Bearer " + token);
    qint64 offset = target ? target->size() : 0;
    if (offset) req.setRawHeader("Range", "bytes=" + QByteArray::number(offset) + "-");
    auto reply = net.get(req);
    QObject::connect(reply, &QNetworkReply::downloadProgress, reply, [progress, offset](qint64 done, qint64 total) {
        progress(offset + done, total < 0 ? -1 : offset + total);
    });
    QEventLoop loop;
    QTimer timeout;
    timeout.setSingleShot(true);
    QObject::connect(&timeout, &QTimer::timeout, reply, &QNetworkReply::abort);
    QObject::connect(reply, &QNetworkReply::finished, &loop, &QEventLoop::quit);
    timeout.start(120000);
    QByteArray body;
    QObject::connect(reply, &QNetworkReply::readyRead, &loop, [&] {
        const int status = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
        if (target && (status == 200 || status == 206)) {
            if (offset && status == 200) { target->resize(0); target->seek(0); offset = 0; }
            const auto data = reply->readAll();
            if (target->write(data) != data.size()) { *error = target->errorString(); reply->abort(); }
        } else body += reply->readAll();
    });
    loop.exec();
    if (reply->error() != QNetworkReply::NoError && error->isEmpty()) {
        if (reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt() == 416)
            *error = QStringLiteral("416：下载进度已失效，请重试。");
        else
            *error = reply->errorString();
    }
    if (!target) body += reply->readAll();
    reply->deleteLater();
    return body;
}
}

QWidget* createReleaseApiPanel(QWidget* parent)
{
    auto panel = new QWidget(parent);
    auto server = new ReleaseHttpServer(panel);
    auto layout = new QVBoxLayout(panel);
    auto help = new QLabel(QStringLiteral("中心机发布版本后，在此启动下载服务。工位输入地址和令牌，下载后在「内网版本库」选择本地版本烧录。"));
    help->setWordWrap(true);
    layout->addWidget(help);
    auto folder = new QLineEdit(ReleaseStore::defaultRoot());
    ReleaseStore::ensureSample(folder->text());
    auto choose = new QPushButton(QStringLiteral("选择中心版本库"));
    auto port = new QLineEdit(QStringLiteral("8766"));
    auto token = new QLineEdit(ReleaseStore::defaultToken());
    token->setEchoMode(QLineEdit::PasswordEchoOnEdit);
    auto gen = new QPushButton(QStringLiteral("生成令牌"));
    auto start = new QPushButton(QStringLiteral("启动下载服务"));
    auto stop = new QPushButton(QStringLiteral("停止服务"));
    auto state = new QLabel(QStringLiteral("已停止"));
    state->setWordWrap(true);
    auto remote = new QLineEdit(QSettings().value("release/remote", QStringLiteral("http://127.0.0.1:8766")).toString());
    QObject::connect(remote, &QLineEdit::textChanged, panel, [](const QString& text) { QSettings().setValue("release/remote", text); });
    auto remoteToken = new QLineEdit;
    remoteToken->setEchoMode(QLineEdit::PasswordEchoOnEdit);
    auto connectButton = new QPushButton(QStringLiteral("连接并获取版本"));
    auto releases = new QComboBox;
    auto download = new QPushButton(QStringLiteral("下载选中版本"));
    auto status = new QLabel;
    status->setWordWrap(true);
    auto form = new QFormLayout;
    form->addRow(QStringLiteral("中心版本库"), folder);
    form->addRow(choose);
    form->addRow(QStringLiteral("下载端口"), port);
    form->addRow(QStringLiteral("访问令牌"), token);
    auto copyToken = new QPushButton(QStringLiteral("复制令牌"));
    auto copyAddress = new QPushButton(QStringLiteral("复制服务地址"));
    form->addRow(gen, copyToken);
    form->addRow(start, copyAddress);
    form->addRow(stop, state);
    form->addRow(QStringLiteral("中心机地址"), remote);
    form->addRow(QStringLiteral("下载令牌"), remoteToken);
    form->addRow(connectButton);
    form->addRow(QStringLiteral("可用版本"), releases);
    form->addRow(download);
    layout->addLayout(form);
    auto docs = new QLabel(QStringLiteral("下载接口：GET /v1/releases、GET /v1/releases/{版本}、GET /v1/releases/{版本}/files/{路径}。请求头 Authorization: Bearer <令牌>。"));
    docs->setWordWrap(true);
    layout->addWidget(docs);
    layout->addWidget(status);
    layout->addStretch();
    QObject::connect(choose, &QPushButton::clicked, panel, [=] {
        const auto path = QFileDialog::getExistingDirectory(panel, QStringLiteral("选择中心版本库"), folder->text());
        if (!path.isEmpty()) { folder->setText(path); QSettings().setValue("release/share", path); }
    });
    QObject::connect(token, &QLineEdit::textChanged, panel, [](const QString& text) { QSettings().setValue("release/token", text); });
    QObject::connect(copyToken, &QPushButton::clicked, panel, [=] { QGuiApplication::clipboard()->setText(token->text()); });
    QObject::connect(copyAddress, &QPushButton::clicked, panel, [=] {
        for (const auto& address : QNetworkInterface::allAddresses()) {
            if (address.protocol() == QAbstractSocket::IPv4Protocol && !address.isLoopback()) {
                QGuiApplication::clipboard()->setText(QStringLiteral("http://%1:%2").arg(address.toString(), port->text()));
                return;
            }
        }
    });
    QObject::connect(gen, &QPushButton::clicked, panel, [=] {
        QByteArray bytes(32, 0);
        for (auto& byte : bytes) byte = char(QRandomGenerator::system()->generate() & 255);
        token->setText(QString::fromLatin1(bytes.toHex()));
    });
    QObject::connect(start, &QPushButton::clicked, panel, [=] {
        bool ok = false; const uint value = port->text().toUInt(&ok);
        if (!ok || value == 0 || value > 65535 || token->text().trimmed().isEmpty() || !QDir(folder->text()).exists()) {
            state->setText(QStringLiteral("请选择版本库并填写有效端口和令牌。")); return;
        }
        if (!server->start(quint16(value), folder->text(), token->text())) {
            state->setText(QStringLiteral("启动失败：") + server->errorString()); return;
        }
        QStringList addresses;
        for (const auto& address : QNetworkInterface::allAddresses())
            if (address.protocol() == QAbstractSocket::IPv4Protocol && !address.isLoopback())
                addresses << QStringLiteral("http://%1:%2").arg(address.toString()).arg(value);
        state->setText(QStringLiteral("运行中：%1\n令牌和文件通过 HTTP 明文传输，请在可信内网使用。").arg(addresses.join("  ")));
        folder->setEnabled(false); port->setEnabled(false); token->setEnabled(false); gen->setEnabled(false);
    });
    QObject::connect(stop, &QPushButton::clicked, panel, [=] {
        server->stop(); state->setText(QStringLiteral("已停止"));
        folder->setEnabled(true); port->setEnabled(true); token->setEnabled(true); gen->setEnabled(true);
    });
    auto baseUrl = [=] {
        QUrl url(remote->text().trimmed());
        if (!url.isValid() || (url.scheme() != "http" && url.scheme() != "https") || url.host().isEmpty()) return QUrl();
        url.setPath({}); url.setQuery(QString()); url.setFragment({}); return url;
    };
    QObject::connect(connectButton, &QPushButton::clicked, panel, [=] {
        auto url = baseUrl(); if (url.isEmpty() || remoteToken->text().isEmpty()) { status->setText(QStringLiteral("请填写中心地址和令牌。")); return; }
        url.setPath("/v1/releases"); releases->clear(); status->setText(QStringLiteral("正在连接…"));
        auto net = new QNetworkAccessManager(panel);
        QNetworkRequest req(url); req.setAttribute(QNetworkRequest::RedirectPolicyAttribute, QNetworkRequest::ManualRedirectPolicy); req.setRawHeader("Authorization", "Bearer " + remoteToken->text().toUtf8());
        auto reply = net->get(req);
        QObject::connect(reply, &QNetworkReply::finished, panel, [=] {
            if (reply->error() != QNetworkReply::NoError) status->setText(reply->errorString());
            else {
                const auto array = QJsonDocument::fromJson(reply->readAll()).array();
                for (const auto& v : array) {
                    const auto obj = v.toObject(); const auto id = obj.value("id").toString();
                    if (ReleaseStore::validId(id)) releases->addItem(id + "  " + obj.value("board").toString() + " / " + obj.value("media").toString(), obj);
                }
                status->setText(QStringLiteral("找到 %1 个版本。").arg(releases->count()));
            }
            reply->deleteLater(); net->deleteLater();
        });
    });
    QObject::connect(download, &QPushButton::clicked, panel, [=] {
        const QJsonObject meta = releases->currentData().toJsonObject();
        const QString id = meta.value("id").toString(); const QUrl base = baseUrl();
        if (!ReleaseStore::validId(id) || base.isEmpty() || remoteToken->text().isEmpty()) return;
        const QString cache = QDir(QStandardPaths::writableLocation(QStandardPaths::AppLocalDataLocation)).filePath("releases");
        const QString tokenCopy = remoteToken->text();
        const QPointer<QLabel> statusGuard(status);
        auto report = [statusGuard](const QString& message) {
            if (!statusGuard) return;
            QMetaObject::invokeMethod(statusGuard, [statusGuard, message] {
                if (statusGuard) statusGuard->setText(message);
            }, Qt::QueuedConnection);
        };
        status->setText(QStringLiteral("正在下载并校验，时间取决于镜像大小…"));
        download->setEnabled(false);
        auto watcher = new QFutureWatcher<QString>(panel);
        QObject::connect(watcher, &QFutureWatcher<QString>::finished, panel, [=] {
            const auto error = watcher->result(); watcher->deleteLater(); download->setEnabled(true);
            status->setText(error.isEmpty() ? QStringLiteral("下载完成。请到「内网版本库」点击刷新本地版本。") : error);
        });
        watcher->setFuture(QtConcurrent::run([=] {
            const QDir root(cache); if (!QDir().mkpath(cache)) return QStringLiteral("无法创建本地缓存。");
            if (root.exists(id)) return QStringLiteral("本地版本已存在。");
            const QString staging = root.filePath(".http-" + id);
            if (!QDir().mkpath(staging)) return QStringLiteral("无法创建下载目录。");
            QDir dir(staging); const auto files = meta.value("files").toObject();
            if (files.isEmpty()) return QStringLiteral("版本清单为空。");
            QNetworkAccessManager net;
            for (auto it = files.begin(); it != files.end(); ++it) {
                const QString name = it.key();
                if (name.isEmpty() || name.startsWith('/') || name.contains('\\') || name.split('/').contains(".."))
                    return QStringLiteral("清单包含无效路径。");
                const QString filename = dir.filePath(name);
                if (!QDir().mkpath(QFileInfo(filename).absolutePath())) return QStringLiteral("无法创建目录。");
                QFile existing(filename);
                if (existing.open(QIODevice::ReadOnly)) {
                    QCryptographicHash previous(QCryptographicHash::Sha256);
                    if (previous.addData(&existing) && QString::fromLatin1(previous.result().toHex()) == it.value().toString())
                        continue;
                }
                existing.close();
                QFile file(filename);
                if (!file.open(QIODevice::ReadWrite) || !file.seek(file.size())) return file.errorString();
                QUrl url(base); url.setPath("/v1/releases/" + id + "/files/" + name);
                report(QStringLiteral("正在下载：%1").arg(name));
                QString error;
                request(net, url, tokenCopy.toUtf8(), &file, &error, [report, name](qint64 done, qint64 total) {
                    const QString amount = total > 0
                        ? QStringLiteral("%1 / %2 MiB").arg(done / 1048576).arg(total / 1048576)
                        : QStringLiteral("%1 MiB").arg(done / 1048576);
                    report(QStringLiteral("正在下载 %1：%2").arg(name, amount));
                });
                if (!error.isEmpty()) {
                    file.close();
                    if (error.contains("416")) file.remove();
                    return error;
                }
                report(QStringLiteral("正在校验：%1").arg(name));
                file.flush(); file.seek(0);
                QCryptographicHash hash(QCryptographicHash::Sha256);
                if (!hash.addData(&file) || QString::fromLatin1(hash.result().toHex()) != it.value().toString()) {
                    file.close(); file.remove(); return QStringLiteral("文件校验失败：") + name;
                }
            }
            QFile manifest(dir.filePath("release.json")); const QByteArray data = QJsonDocument(meta).toJson();
            if (!manifest.open(QIODevice::WriteOnly | QIODevice::Truncate) || manifest.write(data) != data.size() || !manifest.flush())
                return QStringLiteral("写入版本清单失败。");
            manifest.close();
            const QString validation = ReleaseStore::transfer(staging, cache, meta, false, true);
            if (!validation.isEmpty()) return validation;
            if (!QDir().rename(staging,root.filePath(id))) return QStringLiteral("保存版本失败。");
            return QString();
        }));
    });
    return panel;
}
