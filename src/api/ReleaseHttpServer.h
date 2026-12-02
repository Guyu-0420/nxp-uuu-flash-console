#pragma once
#include <QObject>
#include <QTcpServer>

class ReleaseHttpServer : public QObject {
    Q_OBJECT
public:
    explicit ReleaseHttpServer(QObject* parent = nullptr);
    bool start(quint16 port, const QString& directory, const QString& token);
    void stop();
    QString errorString() const { return server.errorString(); }
    quint16 port() const { return server.serverPort(); }
private:
    QTcpServer server;
    QString root;
    QByteArray secret;
};
