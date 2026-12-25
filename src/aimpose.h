#pragma once
#include "weapons.h"
#include <QMatrix4x4>
#include <QQuaternion>
#include <QVector3D>
#include <algorithm>
#include <cmath>

namespace fps::visual {
// Cosmetic viewmodel only. Never feed these transforms back into the camera,
// aim command, collision capsule or authoritative shot direction.
inline float aimWeight(float amount) {
    const float t = std::isfinite(amount) ? std::clamp(amount, 0.f, 1.f) : 0.f;
    return t * t * t * (t * (t * 6.f - 15.f) + 10.f);
}
inline float aimEyeRelief(WeaponKind kind) {
    return kind == WeaponKind::Sniper ? .30f : .34f;
}
class AimTransition {
  public:
    void reset() { m_amount = m_velocity = 0; }
    float amount() const { return float(m_amount); }
    float weight() const { return aimWeight(amount()); }
    void update(bool requested, WeaponKind kind, double dt) {
        if (!fps::supportsAim(kind)) {
            reset();
            m_weapon = kind;
            return;
        }
        if (kind != m_weapon) {
            reset();
            m_weapon = kind;
        }
        if (!std::isfinite(dt) || dt <= 0)
            return;
        // Exact critically damped integration: no oscillation, no render-rate
        // dependence, and a smooth reversal when right-click is toggled twice.
        const double omega = requested ? (kind == WeaponKind::Sniper ? 15. : 19.) : 23.;
        const double target = requested ? 1. : 0.;
        const double offset = m_amount - target;
        const double correction = (m_velocity + omega * offset) * dt;
        const double decay = std::exp(-omega * dt);
        m_amount = target + (offset + correction) * decay;
        m_velocity = (m_velocity - omega * correction) * decay;
        if (m_amount < 0 || m_amount > 1) {
            m_amount = std::clamp(m_amount, 0., 1.);
            m_velocity = 0;
        }
        if (std::abs(m_amount - target) < .00001 && std::abs(m_velocity) < .0001) {
            m_amount = target;
            m_velocity = 0;
        }
    }

  private:
    double m_amount = 0, m_velocity = 0;
    WeaponKind m_weapon = WeaponKind::Count;
};
inline double aimedFov(double hipDegrees, double zoom, float amount) {
    constexpr double pi = 3.14159265358979323846;
    if (!std::isfinite(hipDegrees) || !std::isfinite(zoom))
        return 78.;
    const double magnification = 1. + (std::max(1., zoom) - 1.) * aimWeight(amount);
    return 360. / pi * std::atan(std::tan(std::clamp(hipDegrees, 25., 120.) * pi / 360.) / magnification);
}
inline float aimOverlayOpacity(float amount) {
    // The sighting HUD arrives after the hands have begun raising the weapon.
    return aimWeight((amount - .42f) / .48f);
}
// hipGun maps canonical weapon coordinates into view space. sightFrame is an
// explicit local sight coordinate frame: origin at the rear sight/eye anchor,
// -Z down the sight line and +Y up. The same returned rigid correction MUST be
// applied to both arms and gun, regardless of the baked character's gun scale.
inline QMatrix4x4 aimDownSightPose(const QMatrix4x4 &hipGun, const QMatrix4x4 &sightFrame, float amount,
                                   float eyeRelief) {
    const float weight = aimWeight(amount);
    QMatrix4x4 result;
    if (weight <= 0)
        return result;
    if (!std::isfinite(eyeRelief))
        return result;
    for (int i = 0; i < 16; ++i)
        if (!std::isfinite(hipGun.constData()[i]) || !std::isfinite(sightFrame.constData()[i]))
            return result;
    const auto viewSight = hipGun * sightFrame;
    QMatrix3x3 rotation;
    for (int column = 0; column < 3; ++column) {
        const auto axis = viewSight.column(column).toVector3D().normalized();
        if (axis.lengthSquared() < .99f)
            return result;
        rotation(0, column) = axis.x();
        rotation(1, column) = axis.y();
        rotation(2, column) = axis.z();
    }
    const auto inverse = QQuaternion::fromRotationMatrix(rotation).normalized().conjugated();
    auto turn = QQuaternion::slerp(QQuaternion{}, inverse, weight);
    // Small presentation arc while shouldering, with zero offset at both ends.
    const float arc = std::sin(weight * 3.14159265358979323846f);
    turn = QQuaternion::fromAxisAndAngle({0, 0, 1}, -2.f * arc) * turn;
    const auto current = viewSight.column(3).toVector3D();
    const QVector3D target{0, 0, -std::clamp(eyeRelief, .15f, .70f)};
    auto path = current * (1.f - weight) + target * weight;
    path.setY(path.y() - .018f * arc);
    result.translate(path - turn.rotatedVector(current));
    result.rotate(turn);
    return result;
}
} // namespace fps::visual
