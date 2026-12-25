#include "touchinput.h"

#include <algorithm>
#include <cmath>
#include <utility>

namespace fps {
namespace {
constexpr double DeadZoneFraction = .22;

bool finite(QPointF p) {
    return std::isfinite(p.x()) && std::isfinite(p.y());
}

double length(QPointF p) {
    return std::hypot(p.x(), p.y());
}

double radius(const TouchControl &control) {
    return std::min(control.rect.width(), control.rect.height()) * .5;
}

bool contains(const TouchControl &control, QPointF p) {
    if (control.rect.width() <= 0 || control.rect.height() <= 0)
        return false;
    if (control.circular)
        return length(p - control.rect.center()) <= radius(control);
    return control.rect.contains(p);
}

bool sameLayout(const std::vector<TouchControl> &a, const std::vector<TouchControl> &b) {
    if (a.size() != b.size())
        return false;
    for (std::size_t i = 0; i < a.size(); ++i)
        if (a[i].action != b[i].action || a[i].rect != b[i].rect || a[i].circular != b[i].circular)
            return false;
    return true;
}
} // namespace

void TouchInput::setLayout(const std::vector<TouchControl> &controls, const QRectF &lookArea) {
    if (m_lookArea == lookArea && sameLayout(m_controls, controls))
        return;
    reset();
    m_controls = controls;
    m_lookArea = lookArea;
}

void TouchInput::press(int id, QPointF position) {
    if (!finite(position) || m_fingers.find(id) != m_fingers.end())
        return;

    for (std::size_t i = 0; i < m_controls.size(); ++i) {
        const auto &control = m_controls[i];
        if (!contains(control, position))
            continue;
        // Even an occupied control consumes this hit. A second finger on a
        // joystick/fire button must not unexpectedly become a look gesture.
        if (held(control.action))
            return;
        m_fingers.emplace(id, Finger{control.action, position, static_cast<int>(i)});
        m_pressed.push_back(control.action);
        return;
    }

    if (m_lookArea.contains(position) && !held(TouchAction::Look)) {
        m_fingers.emplace(id, Finger{TouchAction::Look, position, -1});
        m_pressed.push_back(TouchAction::Look);
    }
}

void TouchInput::move(int id, QPointF position) {
    if (!finite(position))
        return;
    const auto it = m_fingers.find(id);
    if (it == m_fingers.end())
        return;
    auto &finger = it->second;
    if (finger.action == TouchAction::Look ||
        (finger.action == TouchAction::Fire && !held(TouchAction::Look)))
        m_lookDelta += position - finger.position;
    // Always update Fire's anchor while a separate Look finger owns aiming, so
    // switching back to Fire aiming cannot replay an old displacement.
    finger.position = position;
}

void TouchInput::release(int id) {
    const auto it = m_fingers.find(id);
    if (it == m_fingers.end())
        return;
    m_released.push_back(it->second.action);
    m_fingers.erase(it);
}

void TouchInput::reset() {
    m_fingers.clear();
    m_pressed.clear();
    m_released.clear();
    m_lookDelta = {};
}

const TouchInput::Finger *TouchInput::fingerFor(TouchAction action) const {
    for (const auto &entry : m_fingers)
        if (entry.second.action == action)
            return &entry.second;
    return nullptr;
}

QPointF TouchInput::movement() const {
    const auto *finger = fingerFor(TouchAction::Move);
    if (!finger || finger->controlIndex < 0)
        return {};
    const auto &control = m_controls[static_cast<std::size_t>(finger->controlIndex)];
    const auto displacement = finger->position - control.rect.center();
    const auto distance = length(displacement);
    if (distance <= radius(control) * DeadZoneFraction || distance == 0)
        return {};
    return displacement / distance;
}

bool TouchInput::held(TouchAction action) const {
    return fingerFor(action) != nullptr;
}

std::vector<TouchAction> TouchInput::takePressed() {
    std::vector<TouchAction> result;
    result.swap(m_pressed);
    return result;
}

std::vector<TouchAction> TouchInput::takeReleased() {
    std::vector<TouchAction> result;
    result.swap(m_released);
    return result;
}

QPointF TouchInput::takeLookDelta() {
    return std::exchange(m_lookDelta, QPointF{});
}

QPointF TouchInput::stickPosition() const {
    const auto *finger = fingerFor(TouchAction::Move);
    for (std::size_t i = 0; i < m_controls.size(); ++i) {
        const auto &control = m_controls[i];
        if (control.action != TouchAction::Move)
            continue;
        const auto center = control.rect.center();
        if (!finger || finger->controlIndex != static_cast<int>(i))
            return center;
        const auto displacement = finger->position - center;
        const auto distance = length(displacement);
        const auto r = std::max(0., radius(control));
        return distance <= r || distance == 0 ? finger->position : center + displacement * (r / distance);
    }
    return {};
}

bool TouchInput::active() const {
    return !m_fingers.empty();
}

} // namespace fps
