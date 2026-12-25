#include "server.h"
#include <QCommandLineParser>
#include <QCoreApplication>
#include <QSocketNotifier>
#include <QTextStream>
#include <csignal>
#ifdef Q_OS_UNIX
#include <unistd.h>
#endif

namespace {
volatile std::sig_atomic_t interrupted = 0;
void interrupt(int) {
    interrupted = 1;
}
} // namespace
int main(int argc, char **argv) {
    QCoreApplication app(argc, argv);
    app.setApplicationName("fps_server");
    app.setApplicationVersion("3.5.0");
    QCommandLineParser parser;
    parser.setApplicationDescription("Boundary FPS 3D headless practice server");
    parser.addHelpOption();
    parser.addVersionOption();
    parser.addOption({"duel","Two opposing players, industrial map, no training bots"});
    parser.addOption({"long-map","Industrial district with the 240m field road"});
    parser.addOption({"bind","Listening address","address","127.0.0.1"});
    parser.addOption({"port", "TCP port (0 chooses an available port)", "port", "45455"});
    parser.addOption({"minutes", "Round duration, 1..30 (starts on start command)", "minutes", "3"});
    parser.addOption(
        {"max-players", "Room capacity, 1..4; guns damage others, grenades damage everyone", "count", "4"});
    parser.process(app);
    bool portOk = false, minutesOk = false, capacityOk = false;
    const int port = parser.value("port").toInt(&portOk), minutes = parser.value("minutes").toInt(&minutesOk),
              capacity = parser.value("max-players").toInt(&capacityOk);
    QTextStream out(stdout), err(stderr);
    if (!portOk || port < 0 || port > 65535 || !minutesOk || minutes < 1 || minutes > 30 || !capacityOk ||
        capacity < 1 || capacity > int(fps::MaxPlayers)) {
        err << "Invalid arguments\n";
        return 2;
    }
    const bool duel=parser.isSet("duel");
    auto map=parser.isSet("long-map")?fps::Map::industrialRoad():(duel?fps::Map::industrialOutpost():fps::Map::training());
    if(duel){if(!parser.isSet("long-map"))map.spawns={{-11,0,15.5},{-1,0,15.5}};map.randomSpawns=false;}
    const QHostAddress address(parser.value("bind"));
    if(address.isNull()){err<<"Invalid bind address\n";return 2;}
    fps::Server server(minutes * 60, duel?2:std::size_t(capacity),map,duel);
    if (!server.listen(quint16(port),address)) {
        err << server.error() << '\n';
        return 1;
    }
    out << "Boundary FPS 3D v3.5.0\nLISTEN "<<address.toString()<<":" << server.port() << "\n"
        << (duel?"双人敌对模式；一个共享世界，两路独立视角。人数上限 ":"全状态练习模式；无 DMA，不进行隐藏坐标保密。人数上限 ") << server.world().capacity() << "。\n"
        << "时限 " << minutes << " 分钟，start 后才开始计时；服务器不需要 DISPLAY/OpenGL。\n"
        << "命令：status | start | pause | resume | ready | minutes 1..30 | quit\n"
        << Qt::flush;
#ifdef Q_OS_UNIX
    QByteArray lineBuffer;
    QSocketNotifier console(STDIN_FILENO, QSocketNotifier::Read);
    QObject::connect(&console, &QSocketNotifier::activated, &app, [&] {
        char bytes[1024];
        const auto n = ::read(STDIN_FILENO, bytes, sizeof(bytes));
        if (n <= 0) {
            console.setEnabled(false);
            return;
        }
        lineBuffer.append(bytes, int(n));
        if (lineBuffer.size() > 4096) {
            lineBuffer.clear();
            out << "Console line too long\n" << Qt::flush;
            return;
        }
        int end = 0;
        while ((end = lineBuffer.indexOf('\n')) >= 0) {
            const auto line = QString::fromUtf8(lineBuffer.left(end)).trimmed();
            lineBuffer.remove(0, end + 1);
            if (line == "quit") {
                app.quit();
                return;
            }
            out << server.admin(line) << '\n' << Qt::flush;
        }
    });
#endif
    std::signal(SIGINT, interrupt);
    std::signal(SIGTERM, interrupt);
    QTimer signalPoll;
    QObject::connect(&signalPoll, &QTimer::timeout, &app, [&] {
        if (interrupted)
            app.quit();
    });
    signalPoll.start(100);
    return app.exec();
}
