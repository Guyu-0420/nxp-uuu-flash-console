#include "api/ReleaseHttpServer.h"
#include "task/ReleaseStore.h"
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QRegularExpression>
#include <QTcpSocket>
#include <QUrl>
#include <functional>
#include <memory>

ReleaseHttpServer::ReleaseHttpServer(QObject* parent) : QObject(parent)
{
    connect(&server, &QTcpServer::newConnection, this, [this] {
        while (auto socket = server.nextPendingConnection()) {
            connect(socket, &QTcpSocket::disconnected, socket, &QObject::deleteLater);
            auto buffer = std::make_shared<QByteArray>();
            connect(socket, &QTcpSocket::readyRead, socket, [this, socket, buffer] {
                buffer->append(socket->readAll());
                auto respond = [socket](int code, const QByteArray& data) {
                    const QByteArray reason = code == 200 ? "OK" : code == 401 ? "Unauthorized"
                        : code == 404 ? "Not Found" : code == 416 ? "Range Not Satisfiable" : "Bad Request";
                    socket->write("HTTP/1.1 " + QByteArray::number(code) + " " + reason
                        + "\r\nContent-Type: application/json\r\nConnection: close\r\nContent-Length: "
                        + QByteArray::number(data.size()) + "\r\n\r\n" + data);
                    socket->disconnectFromHost();
                };
                if (buffer->size() > 16384) { respond(400, "{}"); return; }
                if (!buffer->contains("\r\n\r\n")) return;
                const QList<QByteArray> lines = buffer->split('\n');
                const auto first = lines.first().trimmed().split(' ');
                QByteArray auth, range;
                for (auto line : lines) {
                    line = line.trimmed();
                    if (line.toLower().startsWith("authorization:")) auth = line.mid(14).trimmed();
                    if (line.toLower().startsWith("range:")) range = line.mid(6).trimmed();
                }
                disconnect(socket, &QTcpSocket::readyRead, nullptr, nullptr);
                if (auth != "Bearer " + secret) { respond(401, "{\"error\":\"unauthorized\"}"); return; }
                if (first.size() != 3 || first[0] != "GET") { respond(400, "{}"); return; }
                const QString path = QUrl::fromEncoded(first[1]).path(QUrl::FullyDecoded);
                const QStringList parts = path.split('/', Qt::SkipEmptyParts);
                const QDir base(root);
                if (parts == QStringList{"v1","releases"}) {
                    QJsonArray result;
                    for (const auto& id : base.entryList(QDir::Dirs | QDir::NoDotAndDotDot, QDir::Name)) {
                        if (!ReleaseStore::validId(id)) continue;
                        const auto obj = ReleaseStore::readManifest(QDir(base.filePath(id)));
                        if (obj.value("id").toString() == id) result.append(obj);
                    }
                    respond(200, QJsonDocument(result).toJson(QJsonDocument::Compact)); return;
                }
                if (parts.size() < 3 || parts[0] != "v1" || parts[1] != "releases"
                    || !ReleaseStore::validId(parts[2])) { respond(404, "{}"); return; }
                const QDir release(base.filePath(parts[2]));
                const auto meta = ReleaseStore::readManifest(release);
                if (meta.value("id").toString() != parts[2]) { respond(404, "{}"); return; }
                if (parts.size() == 3) { respond(200, QJsonDocument(meta).toJson(QJsonDocument::Compact)); return; }
                if (parts.size() < 5 || parts[3] != "files") { respond(404, "{}"); return; }
                const QString name = parts.mid(4).join('/');
                if (!meta.value("files").toObject().contains(name) || name.contains('\\')
                    || name.split('/').contains("..") || name.startsWith('/')) { respond(404, "{}"); return; }
                const QFileInfo info(release.filePath(name));
                const QString basePath = QFileInfo(release.absolutePath()).canonicalFilePath() + '/';
                if (!info.isFile() || !info.canonicalFilePath().startsWith(basePath, Qt::CaseInsensitive)) {
                    respond(404, "{}"); return;
                }
                auto file = new QFile(info.absoluteFilePath(), socket);
                if (!file->open(QIODevice::ReadOnly)) { respond(404, "{}"); return; }
                qint64 start = 0;
                if (!range.isEmpty()) {
                    const QRegularExpression re("^bytes=(\\d+)-$");
                    const auto match = re.match(QString::fromLatin1(range));
                    bool ok = false;
                    start = match.captured(1).toLongLong(&ok);
                    if (!match.hasMatch() || !ok || start >= file->size()) { respond(416, "{}"); return; }
                }
                if (!file->seek(start)) { respond(400, "{}"); return; }
                QByteArray h = range.isEmpty() ? "HTTP/1.1 200 OK\r\n" : "HTTP/1.1 206 Partial Content\r\n";
                h += "Content-Type: application/octet-stream\r\nAccept-Ranges: bytes\r\nConnection: close\r\nContent-Length: "
                    + QByteArray::number(file->size() - start) + "\r\n";
                if (!range.isEmpty()) h += "Content-Range: bytes " + QByteArray::number(start) + "-"
                    + QByteArray::number(file->size()-1) + "/" + QByteArray::number(file->size()) + "\r\n";
                socket->write(h + "\r\n");
                auto pump = std::make_shared<std::function<void()>>();
                *pump = [socket, file] {
                    while (socket->bytesToWrite() < 1024*1024 && !file->atEnd()) {
                        const auto bytes = file->read(256*1024);
                        if (bytes.isEmpty()) { socket->abort(); return; }
                        if (socket->write(bytes) < 0) { socket->abort(); return; }
                    }
                    if (file->atEnd() && socket->bytesToWrite() == 0) socket->disconnectFromHost();
                };
                connect(socket, &QTcpSocket::bytesWritten, socket, [pump](qint64){ (*pump)(); });
                (*pump)();
            });
        }
    });
}
bool ReleaseHttpServer::start(quint16 port, const QString& directory, const QString& token)
{
    if (!server.isListening() && QDir(directory).exists() && !token.trimmed().isEmpty()) {
        root = QFileInfo(directory).canonicalFilePath(); secret = token.toUtf8();
        return server.listen(QHostAddress::AnyIPv4, port);
    }
    return false;
}
void ReleaseHttpServer::stop()
{
    server.close();
    for (auto socket : server.findChildren<QTcpSocket*>()) socket->abort();
}
