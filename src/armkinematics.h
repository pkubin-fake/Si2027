#pragma once
#include <QMatrix4x4>
#include <QQuaternion>
#include <QVector3D>
#include <algorithm>
#include <array>
#include <cmath>

namespace fps::visual {
// A pose-relative, non-stretching arm constraint. These are conservative game
// animation limits, not an anatomical/medical model. The authored bind hand is
// the neutral wrist orientation, but a power-grip guard need not be anatomical
// forearm neutral. That separate roll reference is explicit below; no model's
// bone-local axes or a world-up palm convention is assumed.
struct ArmKinematicInput {
    std::array<QVector3D, 3> bind{};       // shoulder, elbow, wrist in mesh space
    std::array<QMatrix4x4, 3> base{};      // current locomotion skin matrices
    QMatrix4x4 shoulderMotion, handMotion; // both in the same mesh space
    float influence = 1;
    float elbowSwivelDegrees = 0;
    float minBendDegrees = 12;
    float maxBendDegrees = 150;
    float maxWristSwingDegrees = 32;
    float maxForearmTwistDegrees = 85;
    // Anatomical zero relative to the authored guard's transported forearm.
    // A guard already supinated 60 degrees uses +60 here; its allowed active
    // raw roll is then [-25,+145], still only 170 degrees total, not a larger
    // wrist deviation. Zero retains every pre-existing caller's convention.
    float forearmNeutralDegrees = 0;
};
struct ArmKinematicResult {
    std::array<QMatrix4x4, 3> palette{};
    QVector3D shoulder, elbow, wrist, requestedWrist;
    // Applying this to the requested hand/weapon transform gives exactly the
    // reached, rotation-limited hand. Correcting position alone detaches a grip
    // when wrist orientation is limited.
    QMatrix4x4 handCorrection;
    float bendDegrees = 0, wristSwingDegrees = 0, forearmTwistDegrees = 0;
    float forearmPronationDegrees = 0;
    bool valid = false;
};
namespace arm_detail {
inline constexpr float Pi = 3.14159265358979323846f;
inline bool finite(QVector3D v) {
    return std::isfinite(v.x()) && std::isfinite(v.y()) && std::isfinite(v.z());
}
inline bool finite(const QMatrix4x4 &m) {
    for (int i = 0; i < 16; ++i)
        if (!std::isfinite(m.constData()[i]))
            return false;
    return true;
}
inline QVector3D safeUnit(QVector3D v, QVector3D fallback) {
    return v.lengthSquared() > 1e-12f ? v.normalized() : fallback;
}
inline QVector3D perpendicular(QVector3D axis) {
    const QVector3D guide = std::abs(axis.x()) < .7f ? QVector3D{1, 0, 0} : QVector3D{0, 1, 0};
    return safeUnit(guide - axis * QVector3D::dotProduct(guide, axis), {0, 0, 1});
}
// q and -q must produce identical twist decomposition, including 180 degrees.
inline QQuaternion canonical(QQuaternion q) {
    if (!std::isfinite(q.lengthSquared()) || q.lengthSquared() < 1e-12f)
        return {};
    q.normalize();
    const auto v = q.vector();
    const float significant = std::abs(v.x()) > 1e-6f ? v.x() : std::abs(v.y()) > 1e-6f ? v.y() : v.z();
    if (q.scalar() < -1e-6f || (std::abs(q.scalar()) <= 1e-6f && significant < 0))
        q = QQuaternion(-q.scalar(), -q.x(), -q.y(), -q.z());
    return q;
}
inline QQuaternion rotation(const QMatrix4x4 &m) {
    // Skin transforms are rigid. Remove harmless floating-point drift before
    // extracting a quaternion so repeated evaluations cannot accumulate scale.
    const auto x = safeUnit(m.mapVector({1, 0, 0}), {1, 0, 0});
    auto y = m.mapVector({0, 1, 0});
    y = safeUnit(y - x * QVector3D::dotProduct(x, y), perpendicular(x));
    const auto z = QVector3D::crossProduct(x, y).normalized();
    QMatrix3x3 r;
    for (int row = 0; row < 3; ++row) {
        r(row, 0) = x[row];
        r(row, 1) = y[row];
        r(row, 2) = z[row];
    }
    return canonical(QQuaternion::fromRotationMatrix(r));
}
inline QQuaternion between(QVector3D from, QVector3D to, QVector3D antipodalAxis) {
    from = safeUnit(from, {0, 0, -1});
    to = safeUnit(to, from);
    const float cosine = std::clamp(QVector3D::dotProduct(from, to), -1.f, 1.f);
    auto axis = QVector3D::crossProduct(from, to);
    if (axis.lengthSquared() < 1e-12f) {
        if (cosine >= 0)
            return {};
        axis = antipodalAxis - from * QVector3D::dotProduct(antipodalAxis, from);
        return canonical(QQuaternion::fromAxisAndAngle(safeUnit(axis, perpendicular(from)), 180));
    }
    return canonical(QQuaternion::fromAxisAndAngle(axis.normalized(), std::acos(cosine) * 180.f / Pi));
}
inline QMatrix4x4 skin(QVector3D bind, QVector3D reached, QQuaternion orientation) {
    QMatrix4x4 m;
    m.translate(reached);
    m.rotate(orientation);
    m.translate(-bind);
    return m;
}
struct SwingTwist {
    QQuaternion swing;
    float twistDegrees = 0;
};
inline SwingTwist decompose(QQuaternion residual, QVector3D axis) {
    residual = canonical(residual);
    const auto projected = axis * QVector3D::dotProduct(residual.vector(), axis);
    QQuaternion twist(residual.scalar(), projected);
    if (twist.lengthSquared() < 1e-10f)
        // A 180-degree swing perpendicular to the axis has no unique twist.
        // Zero is the neutral, deterministic choice rather than an arbitrary
        // full roll of a sleeve between numerically adjacent samples.
        return {residual, 0};
    twist = canonical(twist);
    float angle = 2.f * std::atan2(QVector3D::dotProduct(twist.vector(), axis), twist.scalar()) * 180.f / Pi;
    if (angle > 180)
        angle -= 360;
    if (angle < -180)
        angle += 360;
    return {canonical(residual * twist.conjugated()), angle};
}
inline float rotationDegrees(QQuaternion q) {
    q = canonical(q);
    // atan2 retains precision at zero rotation. acos(q.w) amplifies Qt/CPU
    // normalization noise there into a spurious ~0.1-degree wrist motion.
    return 2.f * std::atan2(q.vector().length(), std::abs(q.scalar())) * 180.f / Pi;
}
inline QQuaternion limitSwing(QQuaternion swing, float limit) {
    swing = canonical(swing);
    const float degrees = rotationDegrees(swing);
    return degrees > limit && degrees > .0001f ? canonical(QQuaternion::slerp({}, swing, limit / degrees))
                                               : swing;
}
} // namespace arm_detail

inline ArmKinematicResult solveArmKinematics(const ArmKinematicInput &input) {
    using namespace arm_detail;
    ArmKinematicResult out;
    for (int i = 0; i < 3; ++i) {
        if (!finite(input.bind[i]) || !finite(input.base[i]))
            return out;
        out.palette[i] = input.base[i];
    }
    out.shoulder = input.base[0].map(input.bind[0]);
    out.elbow = input.base[1].map(input.bind[1]);
    out.wrist = out.requestedWrist = input.base[2].map(input.bind[2]);
    const float upperLength = (input.bind[1] - input.bind[0]).length();
    const float lowerLength = (input.bind[2] - input.bind[1]).length();
    if (!finite(input.shoulderMotion) || !finite(input.handMotion) || upperLength < .0001f ||
        lowerLength < .0001f || !std::isfinite(input.influence) || !std::isfinite(input.elbowSwivelDegrees) ||
        !std::isfinite(input.minBendDegrees) || !std::isfinite(input.maxBendDegrees) ||
        !std::isfinite(input.maxWristSwingDegrees) || !std::isfinite(input.maxForearmTwistDegrees) ||
        !std::isfinite(input.forearmNeutralDegrees))
        return out;
    const float anatomicalLimit = std::clamp(input.maxForearmTwistDegrees, 0.f, 130.f);
    // The authored guard must itself be reachable. Keep the complete active
    // window inside the canonical +/-180 branch, so this offset cannot hide a
    // full revolution or introduce a sign-wrap during the referenced cuts.
    if (std::abs(input.forearmNeutralDegrees) > anatomicalLimit ||
        std::abs(input.forearmNeutralDegrees) + anatomicalLimit >= 180.f)
        return out;
    out.valid = true;
    out.forearmPronationDegrees = -input.forearmNeutralDegrees;
    const auto oldUpper = safeUnit(out.elbow - out.shoulder, {1, 0, 0});
    const auto oldLower = safeUnit(out.wrist - out.elbow, {0, 0, -1});
    out.bendDegrees =
        std::acos(std::clamp(QVector3D::dotProduct(oldUpper, oldLower), -1.f, 1.f)) * 180.f / Pi;
    // Exactly preserve the authored neutral pose, including its original roll.
    // Limits only govern a changed arm, never rewrite someone else's rest mesh.
    if (input.shoulderMotion.isIdentity() && input.handMotion.isIdentity() && input.elbowSwivelDegrees == 0)
        return out;

    const float strength = std::clamp(input.influence, 0.f, 1.f);
    const auto oldShoulder = out.shoulder, oldElbow = out.elbow, oldWrist = out.wrist;
    out.shoulder = input.shoulderMotion.map(oldShoulder);
    const auto requestedHand = input.handMotion * input.base[2];
    out.requestedWrist = requestedHand.map(input.bind[2]);
    const auto authoredRay = safeUnit(input.shoulderMotion.mapVector(oldWrist - oldShoulder), {0, 0, -1});
    const auto ray = safeUnit(out.requestedWrist - out.shoulder, authoredRay);
    auto pole = input.shoulderMotion.mapVector(oldElbow - oldShoulder);
    pole -= authoredRay * QVector3D::dotProduct(pole, authoredRay);
    pole = safeUnit(pole, perpendicular(authoredRay));
    // Parallel transport the authored elbow plane with the reach direction.
    // Re-projecting a fixed world pole alone crosses a singularity as the hand
    // passes it and can flip the elbow to the other side of the chest.
    const auto aim = between(authoredRay, ray, pole);
    pole = aim.rotatedVector(pole);
    pole = QQuaternion::fromAxisAndAngle(ray, std::clamp(input.elbowSwivelDegrees, -30.f, 30.f) * strength)
               .rotatedVector(pole);
    pole = safeUnit(pole - ray * QVector3D::dotProduct(pole, ray), perpendicular(ray));

    const float minBend = std::clamp(input.minBendDegrees, 0.f, 60.f) * strength;
    const float maxBend = 179.9f + (std::clamp(input.maxBendDegrees, 90.f, 175.f) - 179.9f) * strength;
    auto reachAtBend = [&](float degrees) {
        return std::sqrt(std::max(0.f, upperLength * upperLength + lowerLength * lowerLength +
                                           2.f * upperLength * lowerLength * std::cos(degrees * Pi / 180.f)));
    };
    // A small extension reserve leaves an elbow to decelerate through, rather
    // than a perfectly straight chain suddenly switching bend direction.
    const float minimum = std::max(.00001f, reachAtBend(maxBend));
    const float maximum = std::max(minimum, reachAtBend(minBend));
    const float distance = std::clamp((out.requestedWrist - out.shoulder).length(), minimum, maximum);
    out.wrist = out.shoulder + ray * distance;
    const float along =
        (upperLength * upperLength - lowerLength * lowerLength + distance * distance) / (2.f * distance);
    const float height = std::sqrt(std::max(0.f, upperLength * upperLength - along * along));
    out.elbow = out.shoulder + ray * along + pole * height;
    const auto upperDirection = safeUnit(out.elbow - out.shoulder, oldUpper);
    const auto lowerDirection = safeUnit(out.wrist - out.elbow, oldLower);
    const auto upperSwing = between(oldUpper, upperDirection, pole);
    const auto lowerSwing = between(oldLower, lowerDirection, pole);
    const auto upperRotation = upperSwing * rotation(input.base[0]);
    const auto lowerRotation = lowerSwing * rotation(input.base[1]);
    const auto transportedHand = lowerSwing * rotation(input.base[2]);
    const auto desiredHand = rotation(requestedHand);
    const auto residual = decompose(desiredHand * transportedHand.conjugated(), lowerDirection);
    const float wristLimit = 180.f + (std::clamp(input.maxWristSwingDegrees, 0.f, 90.f) - 180.f) * strength;
    const float twistLimit = 180.f + (anatomicalLimit - 180.f) * strength;
    const auto wristSwing = limitSwing(residual.swing, wristLimit);
    const float twist = std::clamp(residual.twistDegrees, input.forearmNeutralDegrees - twistLimit,
                                   input.forearmNeutralDegrees + twistLimit);
    // Share axial roll along the chain. Applying all target orientation at the
    // wrist made the old forearm stationary while its hand rotated ~150deg.
    // Each twist is around that bone's reached axis: endpoints stay connected.
    const auto upperRoll = QQuaternion::fromAxisAndAngle(upperDirection, twist * .25f * strength);
    const auto forearmRoll = QQuaternion::fromAxisAndAngle(lowerDirection, twist * (.82f * strength));
    const auto handRoll = QQuaternion::fromAxisAndAngle(lowerDirection, twist);
    out.palette[0] = skin(input.bind[0], out.shoulder, upperRoll * upperRotation);
    out.palette[1] = skin(input.bind[1], out.elbow, forearmRoll * lowerRotation);
    out.palette[2] = skin(input.bind[2], out.wrist, wristSwing * handRoll * transportedHand);
    out.bendDegrees =
        std::acos(std::clamp(QVector3D::dotProduct(upperDirection, lowerDirection), -1.f, 1.f)) * 180.f / Pi;
    out.wristSwingDegrees = rotationDegrees(wristSwing);
    out.forearmTwistDegrees = twist;
    out.forearmPronationDegrees = twist - input.forearmNeutralDegrees;
    bool invertible = false;
    const auto inverse = requestedHand.inverted(&invertible);
    if (invertible)
        out.handCorrection = out.palette[2] * inverse;
    return out;
}
} // namespace fps::visual
