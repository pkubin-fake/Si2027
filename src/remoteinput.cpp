#include "remoteinput.h"
#include <QElapsedTimer>
#include <QHostAddress>
#include <QTcpServer>
#include <QTcpSocket>
#include <QTimer>
#include <limits>

namespace fps {
namespace {
constexpr quint32 Forward = 1u << 0, Backward = 1u << 1, Left = 1u << 2,
                  Right = 1u << 3, LeanLeft = 1u << 4, LeanRight = 1u << 5,
                  Jump = 1u << 6;
constexpr int MaximumLine = 192, MaximumBuffer = 4096, TimeoutMs = 350;
}

struct RemoteInput::Impl {
    RemoteInput *owner;
    QTcpServer server;
    QTcpSocket *socket = nullptr;
    QTimer watchdog;
    QElapsedTimer lastFrame;
    QByteArray input;
    QString message;
    QString allowedPeer;
    NativeMovementKeys keys;
    quint64 sequence = 0;
    quint16 listenPort = 0;
    bool active = false, leftDown = false, rightDown = false;

    explicit Impl(RemoteInput *value) : owner(value) {}
    void clear(bool notify = true) {
        const bool wasActive = active;
        active = false;
        keys = {};
        sequence = 0;
        if (leftDown && owner->button)
            owner->button(false);
        if (rightDown && owner->rightButton)
            owner->rightButton(false);
        leftDown = rightDown = false;
        if (wasActive && notify && owner->captureChanged)
            owner->captureChanged(false);
    }
    void close(const QString &reason) {
        clear();
        message = reason;
        if (socket) {
            socket->disconnect(owner);
            socket->disconnectFromHost();
            socket->deleteLater();
            socket = nullptr;
        }
        input.clear();
    }
    void setButtons(quint32 buttons) {
        const bool left = buttons & 1u, right = buttons & 2u;
        if (left != leftDown && owner->button)
            owner->button(left);
        if (right != rightDown && owner->rightButton)
            owner->rightButton(right);
        leftDown = left;
        rightDown = right;
    }
    void frame(const QList<QByteArray> &parts) {
        bool okSequence = false, okMask = false, okX = false, okY = false, okButtons = false;
        const auto next = parts[1].toULongLong(&okSequence);
        const auto mask = parts[2].toUInt(&okMask);
        const auto dx = parts[3].toInt(&okX);
        const auto dy = parts[4].toInt(&okY);
        const auto buttons = parts[5].toUInt(&okButtons);
        if (!okSequence || !okMask || !okX || !okY || !okButtons || mask > 0x7fu || buttons > 3u ||
            dx < -32768 || dx > 32767 || dy < -32768 || dy > 32767 ||
            (sequence != 0 && next <= sequence)) {
            close(QStringLiteral("Windows 输入中继协议错误，连接已关闭。"));
            return;
        }
        sequence = next;
        keys.available = true;
        keys.forward = mask & Forward;
        keys.backward = mask & Backward;
        keys.left = mask & Left;
        keys.right = mask & Right;
        keys.leanLeft = mask & LeanLeft;
        keys.leanRight = mask & LeanRight;
        keys.jump = mask & Jump;
        setButtons(buttons);
        lastFrame.restart();
        if ((dx != 0 || dy != 0) && owner->motion)
            owner->motion(QPointF(dx, dy));
    }
    void line(const QByteArray &value) {
        const auto parts = value.simplified().split(' ');
        if (parts.size() == 3 && parts[0] == "HELLO" && parts[1] == "BOUNDARY_INPUT" &&
            parts[2] == "1") {
            socket->write("WELCOME BOUNDARY_INPUT 1\n");
            message = QStringLiteral("Windows 输入中继已连接；在 MobaXterm 中按 F8 捕获。");
        } else if (parts.size() == 1 && parts[0] == "CAPTURE") {
            if (!active) {
                active = true;
                sequence = 0;
                lastFrame.restart();
                if (owner->captureChanged)
                    owner->captureChanged(true);
            }
        } else if (parts.size() == 1 && parts[0] == "RELEASE") {
            clear();
        } else if (parts.size() == 6 && parts[0] == "STATE" && active) {
            frame(parts);
        } else if (parts.size() == 1 && parts[0] == "PING") {
            socket->write("PONG\n");
        } else {
            close(QStringLiteral("Windows 输入中继发送了无效命令。"));
        }
    }
};

RemoteInput::RemoteInput(QObject *parent) : QObject(parent), d(std::make_unique<Impl>(this)) {
    bool ok = false;
    const int requested = qEnvironmentVariableIntValue("FPS_WINDOWS_INPUT_PORT", &ok);
    if (!ok || requested < 0 || requested > std::numeric_limits<quint16>::max()) {
        d->message = QStringLiteral("Windows 输入中继未启用。");
        return;
    }
    d->listenPort = quint16(requested);
    d->allowedPeer = qEnvironmentVariable("FPS_WINDOWS_INPUT_PEER").trimmed();
    connect(&d->server, &QTcpServer::newConnection, this, [this] {
        while (auto *candidate = d->server.nextPendingConnection()) {
            const auto peer = candidate->peerAddress().toString();
            if (d->socket || (!d->allowedPeer.isEmpty() && peer != d->allowedPeer &&
                              peer != QStringLiteral("::ffff:") + d->allowedPeer)) {
                candidate->disconnectFromHost();
                candidate->deleteLater();
                continue;
            }
            d->socket = candidate;
            d->input.clear();
            d->message = QStringLiteral("Windows 输入中继 TCP 已连接，等待握手。");
            connect(candidate, &QTcpSocket::readyRead, this, [this, candidate] {
                if (candidate != d->socket)
                    return;
                d->input += candidate->readAll();
                if (d->input.size() > MaximumBuffer) {
                    d->close(QStringLiteral("Windows 输入中继缓冲超限。"));
                    return;
                }
                int end = 0;
                while (d->socket && (end = d->input.indexOf('\n')) >= 0) {
                    const auto line = d->input.left(end).trimmed();
                    d->input.remove(0, end + 1);
                    if (line.size() > MaximumLine) {
                        d->close(QStringLiteral("Windows 输入中继命令过长。"));
                        return;
                    }
                    d->line(line);
                }
            });
            connect(candidate, &QTcpSocket::disconnected, this, [this, candidate] {
                if (candidate == d->socket) {
                    d->clear();
                    d->socket = nullptr;
                    d->input.clear();
                    d->message = QStringLiteral("Windows 输入中继已断开。");
                }
                candidate->deleteLater();
            });
        }
    });
    if (!d->server.listen(QHostAddress::AnyIPv4, d->listenPort)) {
        d->message = QStringLiteral("无法监听 Windows 输入中继端口 %1：%2")
                         .arg(d->listenPort).arg(d->server.errorString());
        d->listenPort = 0;
        return;
    }
    d->listenPort = d->server.serverPort();
    d->message = QStringLiteral("Windows 输入中继正在监听 %1。").arg(d->listenPort);
    d->watchdog.setInterval(50);
    connect(&d->watchdog, &QTimer::timeout, this, [this] {
        if (d->active && (!d->lastFrame.isValid() || d->lastFrame.elapsed() > TimeoutMs)) {
            d->clear();
            d->message = QStringLiteral("Windows 输入中继超时，已释放全部按键。");
        }
    });
    d->watchdog.start();
}
RemoteInput::~RemoteInput() = default;
bool RemoteInput::listening() const { return d->listenPort != 0; }
bool RemoteInput::connected() const { return d->socket != nullptr; }
bool RemoteInput::captured() const { return d->active; }
void RemoteInput::release() {
    if (d->socket)
        d->socket->write("RELEASE\n");
    d->clear();
}
quint16 RemoteInput::port() const { return d->listenPort; }
QString RemoteInput::status() const { return d->message; }
NativeMovementKeys RemoteInput::movementKeys() const { return d->active ? d->keys : NativeMovementKeys{}; }
} // namespace fps
