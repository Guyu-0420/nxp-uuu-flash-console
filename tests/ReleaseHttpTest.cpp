#include "api/ReleaseHttpServer.h"
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QTemporaryDir>
#include <QtTest>
class ReleaseHttpTest : public QObject {
    Q_OBJECT
private slots:
    void accessAndRange() {
        QTemporaryDir tmp;
        QDir root(tmp.path()); QVERIFY(root.mkpath("r1/assets"));
        QFile f(root.filePath("r1/assets/boot.bin")); QVERIFY(f.open(QIODevice::WriteOnly)); f.write("abcdef"); f.close();
        QFile m(root.filePath("r1/release.json")); QVERIFY(m.open(QIODevice::WriteOnly));
        m.write("{\"id\":\"r1\",\"board\":\"b\",\"media\":\"sd\",\"files\":{\"assets/boot.bin\":\"hash\"}}"); m.close();
        ReleaseHttpServer server; QVERIFY(server.start(0,tmp.path(),"secret"));
        QNetworkAccessManager net;
        auto get = [&](QString path, QByteArray token, QByteArray range) {
            QNetworkRequest req(QUrl(QString("http://127.0.0.1:%1").arg(server.port()) + path));
            req.setRawHeader("Authorization",token); if (!range.isEmpty()) req.setRawHeader("Range",range);
            auto reply=net.get(req); QEventLoop loop;
            QObject::connect(reply,&QNetworkReply::finished,&loop,&QEventLoop::quit); loop.exec();
            const int code=reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
            const auto data=reply->readAll(); reply->deleteLater(); return qMakePair(code,data);
        };
        QCOMPARE(get("/v1/releases","","").first,401);
        QCOMPARE(get("/v1/releases","Bearer secret","").first,200);
        QCOMPARE(get("/v1/releases/r1/files/assets/boot.bin","Bearer secret","bytes=2-"),qMakePair(206,QByteArray("cdef")));
        QCOMPARE(get("/v1/releases/r1/files/assets/boot.bin","Bearer secret","bytes=99-").first,416);
        QCOMPARE(get("/v1/releases/r1/files/release.json","Bearer secret","").first,404);
        QCOMPARE(get("/v1/flash","Bearer secret","").first,404);
        server.stop();
    }
};
QTEST_GUILESS_MAIN(ReleaseHttpTest)
#include "ReleaseHttpTest.moc"
