#include "api/ReleaseHttpServer.h"
#include "task/ReleaseStore.h"

#include <QCommandLineOption>
#include <QCommandLineParser>
#include <QCoreApplication>
#include <QDir>
#include <QNetworkInterface>
#include <QTextStream>
#include <csignal>

// 无界面中心机：只依赖 Qt Core / Network，可直接在 Linux 上编译运行，
// 用于把版本库目录通过 HTTP 分发给各工位（下位机）。
// 与带界面的「中心机分发」页共用同一套 ReleaseHttpServer / ReleaseStore。

namespace {
void onSignal(int) { QCoreApplication::quit(); }
}

int main(int argc, char** argv)
{
    QCoreApplication app(argc, argv);
    QCoreApplication::setOrganizationName(QStringLiteral("UUUFlashConsole"));
    QCoreApplication::setApplicationName(QStringLiteral("UUUFlashConsole"));

    QCommandLineParser parser;
    parser.setApplicationDescription(QStringLiteral("center machine release server (headless)"));
    parser.addHelpOption();
    QCommandLineOption dirOpt({QStringLiteral("d"), QStringLiteral("dir")},
        QStringLiteral("release root directory"), QStringLiteral("dir"), ReleaseStore::defaultRoot());
    QCommandLineOption portOpt({QStringLiteral("p"), QStringLiteral("port")},
        QStringLiteral("listen port"), QStringLiteral("port"), QStringLiteral("8766"));
    QCommandLineOption tokenOpt({QStringLiteral("t"), QStringLiteral("token")},
        QStringLiteral("access token"), QStringLiteral("token"), ReleaseStore::defaultToken());
    QCommandLineOption sampleOpt(QStringLiteral("sample"),
        QStringLiteral("seed a built-in sample release when the root is empty"));
    parser.addOption(dirOpt);
    parser.addOption(portOpt);
    parser.addOption(tokenOpt);
    parser.addOption(sampleOpt);
    parser.process(app);

    QTextStream out(stdout);
    const QString dir = parser.value(dirOpt);
    if (!QDir().mkpath(dir)) { out << "cannot create root: " << dir << '\n'; return 1; }
    if (parser.isSet(sampleOpt)) ReleaseStore::ensureSample(dir);

    bool ok = false;
    const uint port = parser.value(portOpt).toUInt(&ok);
    const QString token = parser.value(tokenOpt);
    if (!ok || port == 0 || port > 65535 || token.trimmed().isEmpty()) {
        out << "invalid port or token\n"; return 1;
    }

    ReleaseHttpServer server;
    if (!server.start(quint16(port), dir, token)) {
        out << "start failed: " << server.errorString() << '\n'; return 1;
    }

    out << "root  : " << dir << '\n';
    out << "token : " << token << '\n';
    for (const auto& address : QNetworkInterface::allAddresses())
        if (address.protocol() == QAbstractSocket::IPv4Protocol && !address.isLoopback())
            out << "addr  : http://" << address.toString() << ':' << port << '\n';
    out << "Ctrl+C to stop\n";
    out.flush();

    std::signal(SIGINT, onSignal);
    std::signal(SIGTERM, onSignal);
    return app.exec();
}
