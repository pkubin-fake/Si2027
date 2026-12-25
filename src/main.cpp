#include "gamewidget.h"
#include "server.h"
#include <QApplication>
#include <QCommandLineParser>
#include <QSurfaceFormat>
#include <QTextStream>
#include <algorithm>
#include <memory>

int main(int argc, char **argv) {
    QSurfaceFormat format;
    format.setRenderableType(QSurfaceFormat::OpenGL);
    format.setVersion(3, 3);
    format.setProfile(QSurfaceFormat::CoreProfile);
    format.setDepthBufferSize(24);
    format.setStencilBufferSize(8);
    bool swapIntervalOk = false;
    const int requestedSwapInterval =
        qEnvironmentVariableIntValue("FPS_SWAP_INTERVAL", &swapIntervalOk);
    format.setSwapInterval(swapIntervalOk ? std::clamp(requestedSwapInterval, 0, 1) : 1);
    QSurfaceFormat::setDefaultFormat(format);
    QApplication app(argc, argv);
    app.setApplicationName("Boundary FPS 3D");
    app.setApplicationVersion("0.26.7");
    Q_INIT_RESOURCE(manual);
    Q_INIT_RESOURCE(mouse_bridge);
    QCommandLineParser parser;
    parser.setApplicationDescription("First-person 3D practice client; not compatible with the old 2D game.");
    parser.addHelpOption();
    parser.addVersionOption();
    parser.addOption({"server", "Server host/IP", "host"});
    parser.addOption({"port", "TCP port", "port", "45455"});
    parser.addOption({"name", "Player name", "name", QStringLiteral("玩家")});
    parser.addOption({"local", "Start an embedded loopback practice server"});
    parser.addOption({"touch", "Show multi-touch controls (keyboard and mouse remain available)"});
    parser.addOption({"keyboard-mouse", "Hide touch controls and use keyboard/mouse only"});
    parser.addOption({"fullscreen", "Fit the game to the display (recommended for a board touchscreen)"});
    parser.addOption({"rifle-model", "Converted private rifle directory (not an FBX file)", "directory"});
    parser.addOption(
        {"character-preview", "Show your complete character without mouse capture (F2 to return)"});
    parser.addOption(
        {"preview-motion",
         "Preview: idle, forward, backward, left, right, forward-left/right, backward-left/right", "motion",
         "idle"});
    parser.addOption({"smoke-test", "Run a short real OpenGL + loopback smoke test"});
    parser.addOption({"benchmark-seconds",
                      "Run an automated local-render benchmark and exit", "seconds", "8"});
    parser.addOption({"capture",
                      "Save a framebuffer PNG and exit (also starts local server unless --server is given)",
                      "path"});
    parser.process(app);
    if (parser.isSet("rifle-model"))
        qputenv("FPS_RIFLE_DIR", parser.value("rifle-model").toUtf8());
    bool ok = false;
    const int port = parser.value("port").toInt(&ok);
    if (!ok || port < 1 || port > 65535 || parser.value("name").trimmed().isEmpty() ||
        parser.value("name").size() > 24) {
        QTextStream(stderr) << "Invalid port or name\n";
        return 2;
    }
    if (parser.isSet("local") && parser.isSet("server")) {
        QTextStream(stderr) << "Choose --local OR --server\n";
        return 2;
    }
    if (parser.isSet("touch") && parser.isSet("keyboard-mouse")) {
        QTextStream(stderr) << "Choose --touch OR --keyboard-mouse\n";
        return 2;
    }
    const bool smoke = parser.isSet("smoke-test") || parser.isSet("capture");
    const bool benchmark = parser.isSet("benchmark-seconds");
    bool benchmarkSecondsOk = false;
    const int benchmarkSeconds = parser.value("benchmark-seconds").toInt(&benchmarkSecondsOk);
    if (benchmark && (!benchmarkSecondsOk || benchmarkSeconds < 2 || benchmarkSeconds > 120)) {
        QTextStream(stderr) << "benchmark-seconds must be 2..120\n";
        return 2;
    }
    std::unique_ptr<fps::Server> localServer;
    if (parser.isSet("local") || ((smoke || benchmark) && !parser.isSet("server"))) {
        localServer = std::make_unique<fps::Server>();
        if (!localServer->listen(0, QHostAddress::LocalHost)) {
            QTextStream(stderr) << localServer->error() << '\n';
            return 1;
        }
    }
    fps::GameWidget window;
    if (parser.isSet("touch") || parser.isSet("keyboard-mouse"))
        window.setTouchControls(parser.isSet("touch"));
    if (localServer)
        window.connectTo("127.0.0.1", localServer->port(), parser.value("name"));
    else if (parser.isSet("server"))
        window.connectTo(parser.value("server"), quint16(port), parser.value("name"));
    if (parser.isSet("fullscreen"))
        window.showFullScreen();
    else
        window.show();
    if (parser.isSet("character-preview"))
        window.setCharacterPreview(true);
    const QStringList motions{"idle",         "forward",       "backward",      "left",          "right",
                              "forward-left", "forward-right", "backward-left", "backward-right"};
    const auto motion = motions.indexOf(parser.value("preview-motion"));
    if (motion < 0) {
        QTextStream(stderr) << "Unknown preview motion\n";
        return 2;
    }
    window.setCharacterPreviewMotion(motion);
    QTimer driver;
    QElapsedTimer deadline;
    QElapsedTimer benchmarkDeadline;
    bool started = false;
    bool benchmarkMeasuring = false;
    deadline.start();
    if (smoke || benchmark) {
        QObject::connect(&driver, &QTimer::timeout, &app, [&] {
            if (window.session().online() && window.session().haveState() && !started) {
                window.session().request("start");
                started = true;
            }
            if (benchmark && started && window.session().view().phase == fps::Phase::Running &&
                deadline.elapsed() > 1800 && !benchmarkMeasuring) {
                window.resetBenchmarkStats();
                benchmarkDeadline.start();
                benchmarkMeasuring = true;
            }
            if (benchmarkMeasuring && benchmarkDeadline.elapsed() >= benchmarkSeconds * 1000) {
                QTextStream(stdout) << "OpenGL: " << window.graphicsInfo() << '\n'
                                    << window.benchmarkStats() << '\n'
                                    << Qt::flush;
                app.exit(0);
            } else if (!benchmark && started && window.session().view().phase == fps::Phase::Running &&
                       deadline.elapsed() > 1800) {
                bool success = window.graphicsReady() && window.isValid();
                if (parser.isSet("capture"))
                    success = success && window.grabFramebuffer().save(parser.value("capture"));
                QTextStream(stdout) << "OpenGL: " << window.graphicsInfo()
                                    << "\n3D loopback smoke: " << (success ? "PASS" : "FAIL") << '\n'
                                    << Qt::flush;
                app.exit(success ? 0 : 3);
            } else if (deadline.elapsed() > (benchmark ? (benchmarkSeconds + 12) * 1000 : 8000)) {
                QTextStream(stderr) << "Smoke timed out: " << window.session().status() << '\n';
                app.exit(4);
            }
        });
        driver.start(25);
    }
    return app.exec();
}
