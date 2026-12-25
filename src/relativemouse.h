#pragma once
#include <QObject>
#include <QPointF>
#include <QString>
#include <functional>
#include <memory>

namespace fps {
struct NativeMovementKeys {
    bool available = false;
    bool forward = false, backward = false, left = false, right = false;
    bool leanLeft = false, leanRight = false, jump = false;
};

// No camera path uses a desktop cursor coordinate. A failed backend fails closed.
class RelativeMouse final : public QObject {
  public:
    explicit RelativeMouse(QObject *parent = nullptr);
    ~RelativeMouse() override;
    void capture(quintptr window, const QString &windowToken);
    void release();
    bool captured() const;
    bool pending() const;
    // True while the operating system still reports a pointer grab owned by
    // this backend, even if a higher-level UI flag has become out of sync.
    bool ownsNativeGrab() const;
    // VNC key-repeat release/press pairs are not a reliable held-key state.
    // Query the X server's current bitmap for continuous movement controls.
    NativeMovementKeys nativeMovementKeys() const;
    // Reserved for backends whose relative movement is delivered by Qt.
    // Xvnc is consumed directly by the X11 grab connection.
    bool usesQtEvents() const;
    // This is available before capture. Xvnc may label forwarded scene clicks
    // as synthesized Qt events, but they still need to start/restart a grab.
    bool configuredForVnc() const;
    QString backend() const;
    QString error() const;
    std::function<void(QPointF)> motion;
    std::function<void(bool)> button;
    std::function<void(bool)> rightButton;
    std::function<void(bool)> captureChanged;
    std::function<void()> altPressed;
    std::function<void(QString)> failed;

  private:
    friend int runUiTests(const QString &);
    friend int runMouseTests();
    void bridgeLine(const QByteArray &line);
    struct Impl;
    std::unique_ptr<Impl> d;
};
} // namespace fps
