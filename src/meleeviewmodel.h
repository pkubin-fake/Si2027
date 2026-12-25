#pragma once
#include "meleepose.h"
#include "meleegrip.h"

namespace fps::visual {
// Presentation is independent of world FOV and hit rays. Keep the shorter blade
// and the bending arm in view, rather than translating a rigid arm with the fist.
inline QVector3D meleeViewmodelOrigin() {
    return {.14f, -.10f, -.80f};
}
// Weapon/closed-fist local basis: -Z is the striking knuckle face; +Y is
// index/thumb side of the finger cage; the reverse blade leaves the -Y pinky
// end. A flat right fist has the thumb/index side toward screen-left, so its
// little-finger blade points RIGHT while the knuckles still strike forward.
// Hand, finger cage and blade all consume this same right-handed basis.
inline QQuaternion meleeViewmodelGrip() {
    const auto z = -QVector3D(-.18f, 0, -1).normalized();
    auto y = QVector3D(-1.f, 0, .18f).normalized();
    const auto x = QVector3D::crossProduct(y, z).normalized();
    y = QVector3D::crossProduct(z, x).normalized();
    QMatrix3x3 basis;
    for (int row = 0; row < 3; ++row) {
        basis(row, 0) = x[row];
        basis(row, 1) = y[row];
        basis(row, 2) = z[row];
    }
    return QQuaternion::fromRotationMatrix(basis).normalized();
}
// The camera-only arm skin has its own authored bind, not the player's chest
// pose. Re-articulate that bind into a forward, two-handed guard before adding
// attack motion. Translating the whole skin would retain the old upright arm
// silhouette and put its cut shoulder inside the view.
inline JointPalette meleeViewmodelBase(const LocomotionRig &rig, JointPalette base, QVector3D gunOrigin,
                                       float gunScale) {
    if (!rig.enabled || !rig.coordinated || rig.jointCount < LocomotionJointCount ||
        !std::isfinite(gunScale) || gunScale <= 0)
        return base;
    const auto cameraOffset = meleeViewmodelOrigin() - gunOrigin;
    for (int side = 0; side < 2; ++side) {
        const int shoulderId = side == 0 ? 15 : 18, elbowId = shoulderId + 1, handId = shoulderId + 2;
        const float sign = side == 0 ? 1.f : -1.f;
        const auto originalShoulder = base[shoulderId].map(rig.bind[shoulderId]);
        const auto originalElbow = base[elbowId].map(rig.bind[elbowId]);
        const auto originalWrist = base[handId].map(rig.bind[handId]);
        const float upperLength = (rig.bind[elbowId] - rig.bind[shoulderId]).length();
        const float lowerLength = (rig.bind[handId] - rig.bind[elbowId]).length();
        if (upperLength < .0001f || lowerLength < .0001f)
            continue;
        // The knife palm sits right/front, while the free palm forms a lower
        // left guard. The short rigs retain extension reserve for the active
        // phase instead of already locking their elbows in the idle pose.
        const QVector3D cameraWrist =
            side == 0 ? QVector3D(.21f, -.18f, -.62f) : QVector3D(-.29f, -.25f, -.66f);
        // The camera arm enters from below/near the viewer. A shoulder staged
        // far below and as deep as the hand makes a genuine high slash
        // unreachable regardless of how large its authored goal becomes.
        const auto rootDirection = (side == 0 ? QVector3D(.33f, -.25f, .94f)
                                              : QVector3D(sign * .65f, -1.20f, .80f)).normalized();
        const float reach = (upperLength + lowerLength) * .75f;
        const auto wrist = cameraWrist - cameraOffset;
        const auto shoulder = wrist + rootDirection * reach;
        const auto solved =
            solveLeg(shoulder, wrist, upperLength, lowerLength, QVector3D(sign * .05f, -.05f, .8f));
        base[shoulderId] = arm_detail::skin(
            rig.bind[shoulderId], shoulder,
            arm_detail::between(originalElbow - originalShoulder, solved.knee - shoulder, {0, 1, 0}) *
                arm_detail::rotation(base[shoulderId]));
        base[elbowId] = arm_detail::skin(
            rig.bind[elbowId], solved.knee,
            arm_detail::between(originalWrist - originalElbow, solved.ankle - solved.knee, {0, 1, 0}) *
                arm_detail::rotation(base[elbowId]));
        // Apply the closed-fist grip to the whole palm. The weapon renderer
        // consumes this exact same matrix; the knife cannot drift off the hand.
        const auto handOrientation =
            (side == 0 ? meleeViewmodelGrip() : QQuaternion()) * arm_detail::rotation(base[handId]);
        base[handId] = arm_detail::skin(rig.bind[handId], solved.ankle, handOrientation);
    }
    return base;
}
inline MeleeGesture framedMeleeGesture(MeleeGesture gesture) {
    // Preserve the actual large diagonal stroke. Compressing Y used to turn
    // the requested low-left/high-right/low-left slashes into low horizontal
    // gestures. Framing belongs to the camera arm rig, not the strike path.
    // Full world-space body turns remain visible to other players. The cropped
    // camera arm rig only needs their smaller shoulder impulse: applying the
    // entire pelvis turn to a detached viewmodel drags its cut shoulder through
    // the edge of the image. Hand travel and the left hand's response stay full.
    gesture.pelvisYaw *= .4f;
    gesture.spineYaw *= .4f;
    gesture.chestYaw *= .4f;
    gesture.bodyPitch *= .4f;
    gesture.bodyRoll *= .4f;
    gesture.hipShift *= .4f;
    gesture.load *= .4f;
    // A cross-body viewmodel cannot keep its cropped shoulder rigidly at the
    // right edge while asking a real-length arm to reach the left of the view.
    // Give the shoulder the same smooth lead as the authored hand path. This
    // is bounded camera presentation only; world chest, collision and hit rays
    // retain the original full-body pose and the weapon stays in the palm.
    const float crossing = std::max(0.f, -gesture.displacement.x()) / .30f;
    const float lead = std::tanh(crossing * crossing);
    const float punch = std::clamp(-gesture.rightShoulderReach.z() / .115f, 0.f, 1.f);
    // A real shoulder-led punch reaches beyond the old elbow-only motion.
    // Its cropped camera sleeve enters from below while the shared clavicle
    // protraction supplies the forward impulse; no arm bone is lengthened.
    gesture.viewmodelShoulderLead = {-.20f * lead, -.12f * punch, -.08f * lead - .035f * punch};
    // This raised reverse-grip guard already sits 60 degrees away from the
    // anatomical thumb-up reference. Keep the same +/-85-degree pronation
    // envelope around that reference, not mistakenly around the authored guard.
    gesture.forearmNeutralDegrees = 60;
    // No camera Euler bias is appended here. The neutral palm owns the grip;
    // the reference's stage-specific wrist turn owns its changing blade facing.
    return gesture;
}
inline LocomotionRig basicMeleeRig(bool viewmodel = false) {
    LocomotionRig rig;
    rig.enabled = rig.coordinated = true;
    rig.leftSupport = false;
    rig.jointCount = LocomotionJointCount;
    rig.bind = {{{0, 0, 0},
                 {0, .82f, 0},
                 {.16f, .82f, 0},
                 {.16f, .48f, -.035f},
                 {.16f, .16f, 0},
                 {.16f, .08f, -.20f},
                 {-.16f, .82f, 0},
                 {-.16f, .48f, -.035f},
                 {-.16f, .16f, 0},
                 {-.16f, .08f, -.20f},
                 {0, .8f, 0},
                 {0, .8f, 0},
                 {0, 1.05f, 0},
                 {0, 1.32f, 0},
                 {0, 1.66f, 0},
                 {.31f, 1.32f, 0},
                 {.40f, 1.12f, -.15f},
                 {.1792f, 1.261f, -.3462f},
                 {-.31f, 1.32f, 0},
                 {-.34f, 1.05f, -.03f},
                 {-.28f, .85f, -.08f}}};
    for (auto &sole : rig.soles)
        for (int i = 0; i < 8; ++i)
            sole[i] = {(i & 1) ? .10f : -.10f, -.16f, (i & 2) ? .08f : -.24f};
    if (viewmodel) {
        for (int i = 1; i < LocomotionJointCount; ++i)
            rig.bind[i] += QVector3D(0, -1.58f, 0);
        // Match the camera-relative chest pivot of the imported arm skins.
        // A pivot left at camera Z=0 swings the fallback shoulder through the
        // edge even though the neutral arms match the same forward guard.
        for (int i = 1; i <= 14; ++i)
            rig.bind[i].setZ(rig.bind[i].z() - .38f);
        rig.bind[15] = {.30f, -.43f, -.48f};
        rig.bind[16] = {.28f, -.28f, -.64f};
        rig.bind[17] = meleeViewmodelOrigin() + QVector3D(-.04f, -.075f, .065f) * .63f;
    }
    return rig;
}
} // namespace fps::visual
