#pragma once
#include "relativemouse.h"
#include <QObject>
#include <QPointF>
#include <functional>
#include <memory>

namespace fps {
// Receives trusted, short-lived input frames from the optional Windows VNC
// relay.  The relay fixes two limitations outside the game process: RFB loses
// simultaneous key state, and an X11 pointer grab cannot confine Windows' own
// cursor.  A heartbeat timeout always fails closed and releases every key.
class RemoteInput final : public QObject {
  public:
    explicit RemoteInput(QObject *parent = nullptr);
    ~RemoteInput() override;
    bool listening() const;
    bool connected() const;
    bool captured() const;
    void release();
    quint16 port() const;
    QString status() const;
    NativeMovementKeys movementKeys() const;
    std::function<void(QPointF)> motion;
    std::function<void(bool)> button;
    std::function<void(bool)> rightButton;
    std::function<void(bool)> captureChanged;

  private:
    struct Impl;
    std::unique_ptr<Impl> d;
};
} // namespace fps
