#pragma once

#include <QPointF>
#include <QRectF>
#include <unordered_map>
#include <vector>

namespace fps {

enum class TouchAction {
    Move,
    Look,
    Fire,
    Scope,
    Jump,
    Reload,
    LeanLeft,
    LeanRight,
    SkillV,
    SkillG,
    CancelSkill,
    Weapon1,
    Weapon2,
    Weapon3,
    Weapon4,
    Weapon5
};

struct TouchControl {
    TouchAction action;
    QRectF rect;
    bool circular = false;
};

// GUI-independent ownership of touch IDs. A finger keeps its original role until
// release, including after leaving its button or the window's visible bounds.
class TouchInput {
  public:
    void setLayout(const std::vector<TouchControl> &controls, const QRectF &lookArea);
    void press(int id, QPointF position);
    void move(int id, QPointF position);
    void release(int id);
    // Cancellation discards edges too: focus loss must not throw a cooked grenade.
    void reset();

    // Screen-space direction: x is right, y is down. Outside the dead zone this
    // always has unit length, independent of how far the finger was displaced.
    QPointF movement() const;
    bool held(TouchAction action) const;
    std::vector<TouchAction> takePressed();
    std::vector<TouchAction> takeReleased();
    QPointF takeLookDelta();
    // Absolute screen position, clamped to the joystick's circle. Neutral returns
    // its fixed center; it does not relocate to the initial finger position.
    QPointF stickPosition() const;
    bool active() const;

  private:
    struct Finger {
        TouchAction action;
        QPointF position;
        int controlIndex;
    };

    const Finger *fingerFor(TouchAction action) const;
    std::vector<TouchControl> m_controls;
    QRectF m_lookArea;
    std::unordered_map<int, Finger> m_fingers;
    std::vector<TouchAction> m_pressed;
    std::vector<TouchAction> m_released;
    QPointF m_lookDelta;
};

} // namespace fps
