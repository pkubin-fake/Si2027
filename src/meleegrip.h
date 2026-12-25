#pragma once
#include "armkinematics.h"
#include "locomotion.h"

namespace fps::visual {
// Canonical exported knife hands strike along -Z. Lay the complete fist flat:
// index/thumb toward the character's left, little-finger blade toward its right.
// This changes the hand AND its attached weapon, never the knife mesh alone.
inline JointPalette meleeWorldGuardBase(const LocomotionRig &rig, JointPalette base) {
    if (!rig.enabled || !rig.coordinated || rig.jointCount < LocomotionJointCount)
        return base;
    const auto shoulder = base[15].map(rig.bind[15]);
    const auto oldElbow = base[16].map(rig.bind[16]);
    const auto oldWrist = base[17].map(rig.bind[17]);
    const float upperLength = (rig.bind[16] - rig.bind[15]).length();
    const float lowerLength = (rig.bind[17] - rig.bind[16]).length();
    // Some exported gun-derived guards put the elbow in FRONT of the wrist.
    // Extending that bind flips the forearm almost a half-turn, so a correctly
    // limited wrist cannot keep its knuckles facing the opponent. Re-stage
    // the complete two-bone arm into a forward guard before the punch starts.
    const auto wrist = shoulder + QVector3D(.25f, -.18f, -1.f).normalized() *
                                      ((upperLength + lowerLength) * .74f);
    const auto solved = solveLeg(shoulder, wrist, upperLength, lowerLength, {.8f, -.55f, .15f});
    const auto elbow = solved.knee;
    const auto upper = arm_detail::safeUnit(elbow - shoulder, {0, -1, 0});
    const auto lower = arm_detail::safeUnit(wrist - elbow, {0, 0, -1});
    // Transport the authored neutral forearm roll into this new flat guard.
    // It is a bind presentation change, not extra active wrist freedom.
    base[15] = arm_detail::skin(rig.bind[15], shoulder,
                               QQuaternion::fromAxisAndAngle(upper, -22.5f) *
                                   arm_detail::between(oldElbow - shoulder, elbow - shoulder, {0, 1, 0}) *
                                   arm_detail::rotation(base[15]));
    base[16] = arm_detail::skin(rig.bind[16], elbow,
                               QQuaternion::fromAxisAndAngle(lower, -73.8f) *
                                   arm_detail::between(oldWrist - oldElbow, wrist - elbow, {0, 1, 0}) *
                                   arm_detail::rotation(base[16]));
    base[17] = arm_detail::skin(rig.bind[17], wrist,
                               QQuaternion::fromAxisAndAngle(0, 0, 1, 90) *
                                   arm_detail::rotation(base[17]));
    return base;
}
} // namespace fps::visual
