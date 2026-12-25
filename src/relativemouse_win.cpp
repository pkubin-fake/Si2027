// Native Windows client. No WSL, PowerShell helper, hook, driver or cursor-warp camera.
#include "relativemouse.h"
#include <QAbstractNativeEventFilter>
#include <QCoreApplication>
#include <QTimer>
#include <cmath>
#include <windows.h>
#ifdef FPS_MOUSE_TESTS
#include <iostream>
#include <stdexcept>
#endif

namespace fps {
struct RelativeMouse::Impl : QAbstractNativeEventFilter {
    RelativeMouse *owner;
    QTimer poll;
    HWND window = nullptr;
    RECT previousClip{}, ourClip{};
    QString message;
    bool active = false, registered = false, ownsClip = false;
    quint64 generation = 0;
    DWORD captureTime = 0;
    explicit Impl(RelativeMouse *o) : owner(o) {}
    bool foreground() const {
        return window && IsWindow(window) && IsWindowVisible(window) && !IsIconic(window) &&
               GetAncestor(GetForegroundWindow(), GA_ROOT) == GetAncestor(window, GA_ROOT);
    }
    void fail(const QString &why) {
        owner->release();
        message = why;
        if (owner->failed)
            owner->failed(why);
    }
    void packet(const RAWMOUSE &mouse) {
        if (!active)
            return;
        const auto current = generation;
        // Tablets/remote absolute coordinates must never be interpreted as a mouse delta.
        if (!(mouse.usFlags & MOUSE_MOVE_ABSOLUTE) && std::abs(double(mouse.lLastX)) < 1000000 &&
            std::abs(double(mouse.lLastY)) < 1000000 && owner->motion && (mouse.lLastX || mouse.lLastY))
            owner->motion({double(mouse.lLastX), double(mouse.lLastY)});
        auto valid = [&] { return active && generation == current; };
        const auto flags = mouse.usButtonFlags;
        if (valid() && (flags & RI_MOUSE_LEFT_BUTTON_DOWN) && owner->button)
            owner->button(true);
        if (valid() && (flags & RI_MOUSE_LEFT_BUTTON_UP) && owner->button)
            owner->button(false);
        if (valid() && (flags & RI_MOUSE_RIGHT_BUTTON_DOWN) && owner->rightButton)
            owner->rightButton(true);
        if (valid() && (flags & RI_MOUSE_RIGHT_BUTTON_UP) && owner->rightButton)
            owner->rightButton(false);
    }
    bool nativeEventFilter(const QByteArray &, void *event, qintptr *) override {
        const auto *msg = static_cast<MSG *>(event);
        if (!active || msg->hwnd != window)
            return false;
        if (!foreground()) {
            owner->release();
            return false;
        }
        if (msg->message == WM_SIZE || msg->message == WM_MOVE) {
            owner->release(); // Never retain an old clip after a window bounds change.
            return false;
        }
        if (msg->message == WM_SYSKEYDOWN && msg->wParam == VK_MENU) {
            if (owner->altPressed)
                owner->altPressed();
            else
                owner->release();
        } else if (msg->message == WM_INPUT && LONG(msg->time - captureTime) >= 0) {
            RAWINPUT input{};
            UINT size = sizeof(input);
            const auto read = GetRawInputData(reinterpret_cast<HRAWINPUT>(msg->lParam), RID_INPUT, &input,
                                              &size, sizeof(RAWINPUTHEADER));
            if (read != UINT(-1) && read >= offsetof(RAWINPUT, data) + sizeof(RAWMOUSE) &&
                input.header.dwType == RIM_TYPEMOUSE)
                packet(input.data.mouse);
        }
        // Qt/DefWindowProc must still do foreground WM_INPUT cleanup.
        return false;
    }
};

RelativeMouse::RelativeMouse(QObject *parent) : QObject(parent), d(std::make_unique<Impl>(this)) {
    QCoreApplication::instance()->installNativeEventFilter(d.get());
    d->poll.setInterval(8);
    d->poll.setTimerType(Qt::PreciseTimer);
    connect(&d->poll, &QTimer::timeout, this, [this] {
        if (d->active && !d->foreground())
            release();
    });
    d->poll.start();
}
RelativeMouse::~RelativeMouse() {
    release();
    QCoreApplication::instance()->removeNativeEventFilter(d.get());
}
bool RelativeMouse::captured() const {
    return d->active;
}
bool RelativeMouse::pending() const {
    return false;
}
bool RelativeMouse::ownsNativeGrab() const {
    return d->ownsClip;
}
NativeMovementKeys RelativeMouse::nativeMovementKeys() const {
    return {};
}
bool RelativeMouse::usesQtEvents() const {
    return false;
}
bool RelativeMouse::configuredForVnc() const {
    return false;
}
QString RelativeMouse::backend() const {
    return QStringLiteral("Windows Raw Input (native)");
}
QString RelativeMouse::error() const {
    return d->message;
}
void RelativeMouse::capture(quintptr nativeWindow, const QString &) {
    release();
    d->message.clear();
    const auto mode = qEnvironmentVariable("FPS_MOUSE_BACKEND", "auto");
    if (mode != "auto" && mode != "windows" && mode != "native") {
        d->fail(QStringLiteral("Windows 原生版只支持 auto / native / windows 鼠标后端。"));
        return;
    }
    d->window = reinterpret_cast<HWND>(nativeWindow);
    DWORD process = 0;
    GetWindowThreadProcessId(d->window, &process);
    if (!d->foreground() || process != GetCurrentProcessId()) {
        d->fail(QStringLiteral("请先点击本游戏窗口，再捕获鼠标。"));
        return;
    }
    RECT client{};
    POINT origin{};
    if (!GetClientRect(d->window, &client) || !ClientToScreen(d->window, &origin) || client.right < 100 ||
        client.bottom < 100 || !GetClipCursor(&d->previousClip)) {
        d->fail(QStringLiteral("无法读取游戏窗口范围。"));
        return;
    }
    // Foreground only; legacy events remain available to Qt menus after release.
    RAWINPUTDEVICE device{1, 2, 0, d->window};
    if (!RegisterRawInputDevices(&device, 1, sizeof(device))) {
        d->fail(QStringLiteral("Windows 原始鼠标注册失败 (%1)。").arg(GetLastError()));
        return;
    }
    d->registered = true;
    const LONG x = origin.x + client.right / 2, y = origin.y + client.bottom / 2;
    d->ourClip = {x, y, x + 1, y + 1};
    if (!ClipCursor(&d->ourClip)) {
        d->fail(QStringLiteral("鼠标限制失败 (%1)。").arg(GetLastError()));
        return;
    }
    d->ownsClip = true;
    d->captureTime = GetTickCount();
    d->active = true;
    if (captureChanged)
        captureChanged(true); // GameWidget sets a balanced Qt blank cursor.
}
void RelativeMouse::release() {
    const bool was = d->active;
    d->active = false;
    ++d->generation;
    if (d->ownsClip) {
        RECT current{};
        if (GetClipCursor(&current) && EqualRect(&current, &d->ourClip))
            ClipCursor(&d->previousClip);
        d->ownsClip = false;
    }
    if (d->registered) {
        RAWINPUTDEVICE device{1, 2, RIDEV_REMOVE, nullptr};
        RegisterRawInputDevices(&device, 1, sizeof(device));
        d->registered = false;
    }
    d->window = nullptr;
    if (was && captureChanged)
        captureChanged(false);
}
void RelativeMouse::bridgeLine(const QByteArray &) {} // WSL IPC is not used by native Windows.

#ifdef FPS_MOUSE_TESTS
int runMouseTests() {
    int checks = 0;
    auto check = [&](bool pass, const char *what) {
        ++checks;
        if (!pass)
            throw std::runtime_error(what);
    };
    try {
        RelativeMouse mouse;
        QPointF total;
        int left = 0, right = 0;
        mouse.motion = [&](QPointF delta) { total += delta; };
        mouse.button = [&](bool down) { left += down ? 1 : -1; };
        mouse.rightButton = [&](bool down) { right += down ? 1 : -1; };
        check(mouse.backend() == "Windows Raw Input (native)", "native backend, no WSL helper");
        mouse.capture(0, {});
        check(!mouse.captured() && !mouse.error().isEmpty(), "invalid/nonforeground capture fails closed");
        const auto hidden = CreateWindowExW(0, L"STATIC", L"FPS non-capturing test", 0, 0, 0, 0, 0,
                                            HWND_MESSAGE, nullptr, GetModuleHandleW(nullptr), nullptr);
        check(hidden != nullptr, "create message-only test window without focus");
        RAWINPUTDEVICE device{1, 2, 0, hidden};
        const bool registered = RegisterRawInputDevices(&device, 1, sizeof(device));
        device = {1, 2, RIDEV_REMOVE, nullptr};
        const bool removed = RegisterRawInputDevices(&device, 1, sizeof(device));
        DestroyWindow(hidden);
        check(registered && removed, "real raw-input registration/removal without cursor confinement");
        RAWMOUSE packet{};
        packet.lLastX = 600;
        packet.lLastY = -20;
        mouse.d->packet(packet);
        check(total.isNull(), "uncaptured motion ignored");
        mouse.d->active = true; // Packet test only: never clip/hide user's desktop cursor.
        mouse.d->packet(packet);
        check(total == QPointF(600, -20), "horizontal and vertical raw counts");
        packet.usFlags = MOUSE_MOVE_ABSOLUTE;
        mouse.d->packet(packet);
        check(total == QPointF(600, -20), "absolute packets cannot rotate camera");
        packet.usFlags = 0;
        packet.lLastX = 1000000;
        mouse.d->packet(packet);
        check(total == QPointF(600, -20), "oversize counts ignored");
        packet = {};
        packet.usButtonFlags = RI_MOUSE_LEFT_BUTTON_DOWN | RI_MOUSE_RIGHT_BUTTON_DOWN;
        mouse.d->packet(packet);
        check(left == 1 && right == 1, "native fire and scope press");
        packet.usButtonFlags = RI_MOUSE_LEFT_BUTTON_UP | RI_MOUSE_RIGHT_BUTTON_UP;
        mouse.d->packet(packet);
        check(left == 0 && right == 0, "native fire and scope release");
        mouse.release();
        packet.usButtonFlags = RI_MOUSE_LEFT_BUTTON_DOWN;
        mouse.d->packet(packet);
        check(left == 0 && !mouse.captured(), "release drops subsequent input");
        mouse.d->active = true;
        mouse.motion = [&](QPointF) { mouse.release(); };
        packet.lLastX = 1;
        mouse.d->packet(packet);
        check(left == 0 && !mouse.captured(), "callback cancellation prevents stale button input");
        std::cout << checks << " Windows native mouse checks passed (no desktop capture)\n";
        return 0;
    } catch (const std::exception &e) {
        std::cerr << "Windows mouse FAIL: " << e.what() << '\n';
        return 1;
    }
}
#endif
} // namespace fps
