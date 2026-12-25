#include "relativemouse.h"
#include <QCoreApplication>
#include <QElapsedTimer>
#include <QFile>
#include <QGuiApplication>
#include <QProcess>
#include <QStandardPaths>
#include <QTemporaryDir>
#include <QTimer>
#include <cmath>
#include <map>
#ifdef FPS_MOUSE_TESTS
#include <iostream>
#include <stdexcept>
#endif
#ifdef FPS_HAS_XINPUT2
// Xlib macros must not leak into Qt headers.
#include <X11/Xlib.h>
#include <X11/keysym.h>
#include <X11/extensions/XInput2.h>
#endif

namespace fps {
struct RelativeMouse::Impl {
    RelativeMouse *owner;
    QProcess process;
    QTemporaryDir directory;
    QTimer poll;
    QElapsedTimer heartbeat, startup;
    QByteArray output;
    QString name, message, token;
    quint64 generation = 0;
    bool active = false, waiting = false, ready = false, windows = false, qtEvents = false;
    bool vnc = false;
#ifdef FPS_HAS_XINPUT2
    Display *display = nullptr;
    int opcode = 0;
    Cursor cursor = 0;
    Window grabbedWindow = None;
    int vncCenterX = 0, vncCenterY = 0, vncWidth = 0, vncHeight = 0;
    QPointF vncLastPosition;
    bool vncHaveLastPosition = false, vncWarpPending = false;
    double vncMotionScale = .45;
    std::map<int, std::pair<bool, bool>> axes;
#endif
    explicit Impl(RelativeMouse *o) : owner(o) {}
    void fail(const QString &reason) {
        owner->release();
        message = reason;
        if (owner->failed)
            owner->failed(reason);
    }
    void send(const QByteArray &line) {
        if (process.state() == QProcess::Running)
            process.write(line + '\n');
    }
    void request() {
        send("CAPTURE " + QByteArray::number(generation));
    }
#ifdef FPS_HAS_XINPUT2
    bool initializeX11() {
        if (display)
            return true;
        if (QGuiApplication::platformName() != "xcb") {
            fail(QStringLiteral("需要 xcb/XInput2；请用 QT_QPA_PLATFORM=xcb 启动。"));
            return false;
        }
        display = XOpenDisplay(nullptr);
        int event = 0, error = 0, major = 2, minor = 1;
        if (!display || !XQueryExtension(display, "XInputExtension", &opcode, &event, &error) ||
            XIQueryVersion(display, &major, &minor) != Success || major < 2 || (major == 2 && minor < 1)) {
            fail(QStringLiteral("显示服务器缺少 XInput2 2.1，相对鼠标不可用。"));
            if (display)
                XCloseDisplay(display);
            display = nullptr;
            return false;
        }
        char bits[] = {0};
        const auto bitmap = XCreateBitmapFromData(display, DefaultRootWindow(display), bits, 1, 1);
        XColor black{};
        cursor = XCreatePixmapCursor(display, bitmap, bitmap, &black, &black, 0, 0);
        XFreePixmap(display, bitmap);
        unsigned char mask[XIMaskLen(XI_LASTEVENT)] = {};
        XISetMask(mask, XI_RawMotion);
        XISetMask(mask, XI_DeviceChanged);
        XIEventMask selection{XIAllMasterDevices, int(sizeof(mask)), mask};
        XISelectEvents(display, DefaultRootWindow(display), &selection, 1);
        XSync(display, False);
        return true;
    }
    std::pair<bool, bool> relativeAxes(int source) {
        const auto found = axes.find(source);
        if (found != axes.end())
            return found->second;
        std::pair<bool, bool> result{};
        int count = 0;
        if (auto *devices = XIQueryDevice(display, source, &count)) {
            for (int i = 0; i < count; ++i)
                for (int j = 0; j < devices[i].num_classes; ++j)
                    if (devices[i].classes[j]->type == XIValuatorClass) {
                        const auto *v = reinterpret_cast<XIValuatorClassInfo *>(devices[i].classes[j]);
                        if (v->number == 0)
                            result.first = v->mode == XIModeRelative;
                        if (v->number == 1)
                            result.second = v->mode == XIModeRelative;
                    }
            XIFreeDeviceInfo(devices);
        }
        return axes[source] = result;
    }
    void drainX11() {
        if (!display)
            return;
        bool haveVncMotion = false;
        QPointF vncMotion;
        QPointF latestVncPosition;
        // Bound each GUI turn; leftover events are drained on the next timer tick.
        for (int i = 0; i < 4096 && XPending(display); ++i) {
            XEvent event;
            XNextEvent(display, &event);
            if (active && vnc && event.type == MotionNotify) {
                const QPointF current(event.xmotion.x, event.xmotion.y);
                latestVncPosition = current;
                const QPointF center(vncCenterX, vncCenterY);
                // XWarpPointer changes the server cursor, but a VNC viewer may
                // keep its Windows cursor at the old absolute position.  The
                // centre acknowledgement is control traffic, not camera input.
                if (vncWarpPending && (current - center).manhattanLength() <= 2.) {
                    vncWarpPending = false;
                    continue;
                }
                if (!vncHaveLastPosition) {
                    vncLastPosition = current;
                    vncHaveLastPosition = true;
                    continue;
                }
                const QPointF step = current - vncLastPosition;
                vncLastPosition = current;
                // A viewer/server resynchronisation can teleport the absolute
                // cursor. Rebase instead of turning that teleport into yaw and
                // pitch. Ordinary hand motion is far below this bound.
                const double maxX = std::max(48., vncWidth * .28);
                const double maxY = std::max(32., vncHeight * .28);
                if (std::abs(step.x()) > maxX || std::abs(step.y()) > maxY)
                    continue;
                vncMotion += step;
                haveVncMotion = haveVncMotion || !step.isNull();
            } else if (event.type == GenericEvent && event.xcookie.extension == opcode &&
                XGetEventData(display, &event.xcookie)) {
                if (event.xcookie.evtype == XI_DeviceChanged)
                    axes.clear();
                if (active && event.xcookie.evtype == XI_RawMotion) {
                    const auto *raw = static_cast<XIRawEvent *>(event.xcookie.data);
                    const auto modes = relativeAxes(raw->sourceid);
                    QPointF delta;
                    const double *value = raw->raw_values;
                    for (int axis = 0; axis < raw->valuators.mask_len * 8; ++axis)
                        if (XIMaskIsSet(raw->valuators.mask, axis)) {
                            const double v = *value++;
                            if (axis == 0 && modes.first)
                                delta.setX(v);
                            if (axis == 1 && modes.second)
                                delta.setY(v);
                        }
                    if (std::isfinite(delta.x()) && std::isfinite(delta.y()) && owner->motion)
                        owner->motion(delta);
                }
                XFreeEventData(display, &event.xcookie);
            } else if (active && (event.type == ButtonPress || event.type == ButtonRelease)) {
                if (event.xbutton.button == Button1 && owner->button)
                    owner->button(event.type == ButtonPress);
                else if (event.xbutton.button == Button3 && owner->rightButton)
                    owner->rightButton(event.type == ButtonPress);
            }
        }
        if (active && vnc && grabbedWindow != None) {
            if (haveVncMotion && std::isfinite(vncMotion.x()) && std::isfinite(vncMotion.y()) &&
                owner->motion)
                owner->motion(vncMotion * vncMotionScale);
            // Recenter only near an edge.  Preserve the last viewer position so
            // its next absolute packet is still measured against the viewer,
            // not blindly against the server-side centre.
            const int edgeX = std::max(24, vncWidth / 12);
            const int edgeY = std::max(24, vncHeight / 12);
            if (vncHaveLastPosition && !vncWarpPending &&
                (latestVncPosition.x() < edgeX || latestVncPosition.x() > vncWidth - edgeX ||
                 latestVncPosition.y() < edgeY || latestVncPosition.y() > vncHeight - edgeY)) {
                XWarpPointer(display, None, grabbedWindow, 0, 0, 0, 0, vncCenterX, vncCenterY);
                vncWarpPending = true;
                XFlush(display);
            }
        }
    }
#endif
};

RelativeMouse::RelativeMouse(QObject *parent) : QObject(parent), d(std::make_unique<Impl>(this)) {
    d->poll.setInterval(8);
    d->poll.setTimerType(Qt::PreciseTimer);
    connect(&d->poll, &QTimer::timeout, this, [this] {
#ifdef FPS_HAS_XINPUT2
        d->drainX11();
#endif
        if (d->windows && d->ready && d->heartbeat.elapsed() > 400) {
            d->send("PING");
            d->heartbeat.restart();
        }
        if (d->windows && d->waiting && d->startup.elapsed() > 12000)
            d->fail(QStringLiteral("Windows 鼠标助手启动或捕获超时，请重新点击画面。"));
    });
    connect(&d->process, &QProcess::readyReadStandardOutput, this, [this] {
        d->output += d->process.readAllStandardOutput();
        if (d->output.size() > 65536) {
            d->output.clear();
            d->fail(QStringLiteral("鼠标助手协议缓冲超限。"));
            return;
        }
        int end;
        while ((end = d->output.indexOf('\n')) >= 0) {
            const auto line = d->output.left(end).trimmed();
            d->output.remove(0, end + 1);
            bridgeLine(line);
        }
    });
    connect(&d->process, &QProcess::errorOccurred, this, [this](QProcess::ProcessError) {
        d->ready = false;
        d->fail(QStringLiteral("无法运行 Windows 鼠标助手：%1").arg(d->process.errorString()));
    });
    connect(&d->process, qOverload<int, QProcess::ExitStatus>(&QProcess::finished), this,
            [this](int code, QProcess::ExitStatus) {
                d->ready = false;
                if (d->active || d->waiting)
                    d->fail(QStringLiteral("鼠标助手退出 (%1)：%2")
                                .arg(code)
                                .arg(QString::fromLocal8Bit(d->process.readAllStandardError()).left(180)));
            });
    d->poll.start();
}
RelativeMouse::~RelativeMouse() {
    release();
    d->poll.stop();
    // No GUI callbacks may run while our owner is being destroyed.
    d->process.disconnect(this);
    d->send("QUIT");
    d->process.closeWriteChannel();
    if (d->process.state() != QProcess::NotRunning && !d->process.waitForFinished(700)) {
        d->process.kill();
        d->process.waitForFinished(300);
    }
#ifdef FPS_HAS_XINPUT2
    if (d->display) {
        if (d->cursor)
            XFreeCursor(d->display, d->cursor);
        XCloseDisplay(d->display);
    }
#endif
}
bool RelativeMouse::captured() const {
    return d->active;
}
bool RelativeMouse::pending() const {
    return d->waiting;
}
bool RelativeMouse::ownsNativeGrab() const {
#ifdef FPS_HAS_XINPUT2
    return d->grabbedWindow != None;
#else
    return false;
#endif
}
NativeMovementKeys RelativeMouse::nativeMovementKeys() const {
    NativeMovementKeys result;
#ifdef FPS_HAS_XINPUT2
    if (!d->display || !d->active || !d->vnc)
        return result;
    char keys[32] = {};
    if (!XQueryKeymap(d->display, keys))
        return result;
    result.available = true;
    auto down = [&](KeySym symbol) {
        const KeyCode code = XKeysymToKeycode(d->display, symbol);
        return code != 0 && (keys[code >> 3] & (1 << (code & 7))) != 0;
    };
    result.forward = down(XK_w) || down(XK_W) || down(XK_Up);
    result.backward = down(XK_s) || down(XK_S) || down(XK_Down);
    result.left = down(XK_a) || down(XK_A) || down(XK_Left);
    result.right = down(XK_d) || down(XK_D) || down(XK_Right);
    result.leanLeft = down(XK_q) || down(XK_Q);
    result.leanRight = down(XK_e) || down(XK_E);
    result.jump = down(XK_space);
#endif
    return result;
}
bool RelativeMouse::usesQtEvents() const {
    return d->active && d->qtEvents;
}
bool RelativeMouse::configuredForVnc() const {
    return qEnvironmentVariable("FPS_MOUSE_BACKEND", "auto") == "vnc";
}
QString RelativeMouse::backend() const {
    return d->name;
}
QString RelativeMouse::error() const {
    return d->message;
}

void RelativeMouse::capture(quintptr window, const QString &windowToken) {
    release();
    ++d->generation;
    d->message.clear();
    d->vnc = false;
    const auto mode = qEnvironmentVariable("FPS_MOUSE_BACKEND", "auto");
    if (mode != "auto" && mode != "xinput2" && mode != "windows" && mode != "vnc") {
        d->fail(QStringLiteral("未知 FPS_MOUSE_BACKEND，只支持 auto / xinput2 / windows / vnc。"));
        return;
    }
    d->qtEvents = false;
    d->vnc = mode == "vnc";
    if (d->vnc) {
        Q_UNUSED(windowToken);
        d->name = QStringLiteral("Xvnc confined X11 pointer delta");
#ifdef FPS_HAS_XINPUT2
        if (QGuiApplication::platformName() != "xcb") {
            d->fail(QStringLiteral("VNC鼠标抓取需要QT_QPA_PLATFORM=xcb。"));
            return;
        }
        if (!d->display)
            d->display = XOpenDisplay(nullptr);
        if (!d->display) {
            d->fail(QStringLiteral("无法打开X11显示，VNC鼠标抓取失败。"));
            return;
        }
        XWindowAttributes attributes{};
        if (!XGetWindowAttributes(d->display, Window(window), &attributes) || attributes.width < 2 ||
            attributes.height < 2) {
            d->fail(QStringLiteral("无法读取VNC游戏窗口尺寸。"));
            return;
        }
        while (XPending(d->display)) {
            XEvent stale;
            XNextEvent(d->display, &stale);
        }
        const auto result = XGrabPointer(
            d->display, Window(window), False,
            PointerMotionMask | ButtonPressMask | ButtonReleaseMask, GrabModeAsync, GrabModeAsync,
            Window(window), None, CurrentTime);
        if (result != GrabSuccess) {
            d->fail(QStringLiteral("VNC X11鼠标抓取失败 (%1)。").arg(result));
            return;
        }
        d->grabbedWindow = Window(window);
        d->vncWidth = attributes.width;
        d->vncHeight = attributes.height;
        d->vncCenterX = attributes.width / 2;
        d->vncCenterY = attributes.height / 2;
        d->vncHaveLastPosition = false;
        d->vncWarpPending = true;
        bool vncScaleOk = false;
        const double requestedVncScale =
            QString::fromLocal8Bit(qgetenv("FPS_MOUSE_VNC_SCALE")).toDouble(&vncScaleOk);
        d->vncMotionScale = vncScaleOk ? std::clamp(requestedVncScale, .05, 1.) : .45;
        XWarpPointer(d->display, None, d->grabbedWindow, 0, 0, 0, 0, d->vncCenterX, d->vncCenterY);
        XSync(d->display, False);
#else
        Q_UNUSED(window);
        d->fail(QStringLiteral("此构建没有X11/XInput2，无法约束VNC指针。"));
        return;
#endif
        d->active = true;
        if (captureChanged)
            captureChanged(true);
        return;
    }
    d->windows = mode == "windows" || (mode == "auto" && (!qEnvironmentVariableIsEmpty("WSL_INTEROP") ||
                                                          !qEnvironmentVariableIsEmpty("WSL_DISTRO_NAME")));
    if (d->windows) {
        d->name = "Windows Raw Input / WSL";
        d->waiting = true;
        d->startup.restart();
        if (d->process.state() == QProcess::Running) {
            if (d->ready)
                d->request();
            return;
        }
        d->token = windowToken;
        d->output.clear();
        d->ready = false;
        for (const auto &file : {"windows_raw_mouse.cs", "windows_raw_mouse.ps1"}) {
            const auto destination = d->directory.filePath(file);
            if (QFile::exists(destination))
                continue;
            if (!QFile::copy(QString(":/platform/") + file, destination)) {
                d->fail(QStringLiteral("无法准备内置鼠标助手文件。"));
                return;
            }
        }
        QProcess path;
        path.start("wslpath", {"-w", d->directory.filePath("windows_raw_mouse.ps1")});
        if (!path.waitForFinished(1500) || path.exitCode() != 0) {
            d->fail(QStringLiteral("wslpath 不可用，无法启动 Windows 原始鼠标助手。"));
            return;
        }
        const auto script = QString::fromLocal8Bit(path.readAllStandardOutput()).trimmed();
        d->process.start("powershell.exe",
                         {"-NoProfile", "-NonInteractive", "-WindowStyle", "Hidden", "-ExecutionPolicy",
                          "Bypass", "-File", script, "-WindowToken", d->token});
        return;
    }
    d->name = "XInput2 RawMotion";
#ifdef FPS_HAS_XINPUT2
    if (!d->initializeX11())
        return;
    d->drainX11(); // Discard motion from before this capture generation.
    const auto result = XGrabPointer(d->display, Window(window), False, ButtonPressMask | ButtonReleaseMask,
                                     GrabModeAsync, GrabModeAsync, Window(window), d->cursor, CurrentTime);
    if (result != GrabSuccess) {
        d->fail(QStringLiteral("X11 鼠标捕获失败 (%1)，请松开鼠标后重新点击。").arg(result));
        return;
    }
    d->grabbedWindow = Window(window);
    XSync(d->display, False);
    d->drainX11();
    d->active = true;
    if (captureChanged)
        captureChanged(true);
#else
    Q_UNUSED(window);
    d->fail(QStringLiteral("此构建没有 XInput2，请安装 libxi-dev 后重新编译。"));
#endif
}
void RelativeMouse::release() {
    const bool was = d->active || d->waiting;
    const auto old = d->generation++;
    if (d->windows)
        d->send("RELEASE " + QByteArray::number(old));
#ifdef FPS_HAS_XINPUT2
    else if (d->display && (d->active || d->grabbedWindow != None)) {
        XUngrabPointer(d->display, CurrentTime);
        // Wait until Xvnc has processed the ungrab before opening settings.
        XSync(d->display, False);
        d->grabbedWindow = None;
    }
#endif
    d->active = d->waiting = false;
    d->vnc = false;
    d->vncHaveLastPosition = d->vncWarpPending = false;
    if (was && captureChanged)
        captureChanged(false);
}
void RelativeMouse::bridgeLine(const QByteArray &line) {
    if (!d->windows)
        return;
    const auto parts = line.split(' ');
    if (parts.isEmpty())
        return;
    if (line == "READY 1") {
        d->ready = true;
        d->heartbeat.start();
        if (d->waiting)
            d->request();
        return;
    }
    if (parts.size() < 2)
        return;
    bool ok = false;
    const auto generation = parts[1].toULongLong(&ok);
    if (!ok || generation != d->generation)
        return; // In-flight events from an old capture may never re-lock or move us.
    if (parts[0] == "LOCKED" && d->waiting) {
        d->waiting = false;
        d->active = true;
        if (captureChanged)
            captureChanged(true);
    } else if (parts[0] == "MOVE" && parts.size() == 4 && d->active) {
        bool xOk = false, yOk = false;
        const double x = parts[2].toDouble(&xOk), y = parts[3].toDouble(&yOk);
        if (xOk && yOk && std::isfinite(x) && std::isfinite(y) && std::abs(x) < 1000000 &&
            std::abs(y) < 1000000 && motion)
            motion({x, y});
    } else if (parts[0] == "BUTTON" && parts.size() == 3 && d->active && button &&
               (parts[2] == "0" || parts[2] == "1")) {
        button(parts[2] == "1");
    } else if (parts[0] == "RIGHT" && parts.size() == 3 && d->active && rightButton &&
               (parts[2] == "0" || parts[2] == "1")) {
        rightButton(parts[2] == "1");
    } else if (parts[0] == "ALT" && d->active) {
        if (altPressed)
            altPressed();
        else
            release();
    } else if (parts[0] == "RELEASED") {
        release();
    } else if (parts[0] == "ERROR") {
        d->fail(QStringLiteral("鼠标助手：%1").arg(QString::fromUtf8(line.mid(line.indexOf(' ', 6) + 1))));
    }
}
#ifdef FPS_MOUSE_TESTS
int runMouseTests() {
    int checks = 0;
    auto check = [&](bool pass, const char *message) {
        ++checks;
        if (!pass)
            throw std::runtime_error(message);
    };
    try {
        RelativeMouse mouse;
        const QByteArray originalBackend = qgetenv("FPS_MOUSE_BACKEND");
        qputenv("FPS_MOUSE_BACKEND", "vnc");
        check(mouse.configuredForVnc(), "VNC mode visible before capture");
        qputenv("FPS_MOUSE_BACKEND", "auto");
        check(!mouse.configuredForVnc(), "non-VNC mode remains explicit");
        if (originalBackend.isNull())
            qunsetenv("FPS_MOUSE_BACKEND");
        else
            qputenv("FPS_MOUSE_BACKEND", originalBackend);
        mouse.d->windows = true;
        mouse.d->generation = 7;
        mouse.d->waiting = true;
        QPointF total;
        bool firing = false, rightDown = false;
        mouse.motion = [&](QPointF delta) { total += delta; };
        mouse.button = [&](bool down) { firing = down; };
        mouse.rightButton = [&](bool down) { rightDown = down; };
        mouse.altPressed = [&] { mouse.release(); };
        mouse.bridgeLine("LOCKED 6");
        check(mouse.pending() && !mouse.captured(), "stale LOCKED ignored");
        mouse.bridgeLine("LOCKED 7");
        check(mouse.captured() && !mouse.pending(), "current capture acknowledged");
        mouse.bridgeLine("MOVE 7 600 -20");
        check(total == QPointF(600, -20), "relative counts accepted");
        mouse.bridgeLine("MOVE 6 9999 9999");
        mouse.bridgeLine("MOVE 7 nan 0");
        mouse.bridgeLine("MOVE 7 0 inf");
        mouse.bridgeLine("MOVE 7 10000000 0");
        mouse.bridgeLine("MOVE 7 not-a-number 0");
        check(total == QPointF(600, -20), "stale/nonfinite/malformed/oversize counts rejected");
        mouse.bridgeLine("BUTTON 7 1");
        check(firing, "native fire press");
        mouse.bridgeLine("BUTTON 7 0");
        check(!firing, "native fire release");
        mouse.bridgeLine("RIGHT 6 1");
        mouse.bridgeLine("RIGHT 7 invalid");
        check(!rightDown, "stale and malformed right button ignored");
        mouse.bridgeLine("RIGHT 7 1");
        check(rightDown, "native scope press");
        mouse.bridgeLine("RIGHT 7 0");
        check(!rightDown, "native scope release");
        mouse.bridgeLine("ALT 7");
        check(!mouse.captured() && !mouse.pending(), "Alt cancels native capture");
        mouse.bridgeLine("MOVE 7 300 300");
        mouse.bridgeLine("LOCKED 7");
        mouse.bridgeLine("RIGHT 7 1");
        check(!mouse.captured() && total == QPointF(600, -20),
              "late frames cannot re-lock or move after Alt");
        check(!rightDown, "late right press cannot toggle scope after release");
        mouse.d->waiting = true;
        const auto cancelled = mouse.d->generation;
        mouse.release();
        mouse.bridgeLine("LOCKED " + QByteArray::number(cancelled));
        check(!mouse.captured() && !mouse.pending(), "cancelled startup cannot later capture");
        std::cout << checks << " relative mouse protocol checks passed\n";
        return 0;
    } catch (const std::exception &e) {
        std::cerr << "Relative mouse protocol FAIL: " << e.what() << '\n';
        return 1;
    }
}
#endif
} // namespace fps
