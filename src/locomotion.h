#pragma once
#include <QMatrix4x4>
#include <QVector3D>
#include <array>
#include <cstdint>

namespace fps::visual {
// Versioned profiles: the original 12 lower joints, or 21 coordinated body/arm joints.
constexpr int LegacyLocomotionJointCount = 12;
constexpr int LocomotionJointCount = 21;
inline constexpr int JointParents[LocomotionJointCount]{-1, 0, 1,  2,  3,  4,  1,  6,  7,  8, 1,
                                                        1,  1, 12, 13, 13, 15, 16, 13, 18, 19};
struct LocomotionRig {
    bool enabled = false, coordinated = false;
    // Optional per-pose binding. Old packs keep both palms attached to the gun;
    // single-handed poses let the left arm follow the body rather than a socket.
    bool leftSupport = true;
    bool dualWield = false; // Both palms stabilize independently held weapons.
    int jointCount = LegacyLocomotionJointCount;
    std::array<QVector3D, LocomotionJointCount> bind{};
    // Sole samples relative to the ankle, retaining each model's original shoes/heels.
    std::array<std::array<QVector3D, 8>, 2> soles{};
    float stride = 2.4f;
};
struct GaitState {
    double distance = 0;
    // The visual cycle adjusts stride/cadence without changing root motion.
    // Negative means a hand-authored/legacy state: use distance and the nominal rig stride.
    double cycleDistance = -1;
    float weight = 0, air = 0, landing = 0;
    float speed = 0;
    // Independent envelopes for anticipation, extension, flight, contact and recovery.
    float jump = 0, crouch = 0, push = 0, tuck = 0, reach = 0, cushion = 0, fabric = 0;
    float lead = 0, carry = 0, prep = 0, phaseOffset = 0;
    bool airborne = false;
    // Classify the measured movement BEFORE direction interpolation. Otherwise the first
    // frame of A/D passes through a diagonal and momentarily twists the pelvis.
    float lateral = -1;
    float orientation = 0;         // Smoothed body warp in degrees, separate from foot travel direction.
    QVector3D direction{0, 0, -1}; // Character-local horizontal direction, not camera pitch.
};
class Locomotion {
  public:
    void update(QVector3D position, float yaw, bool grounded, bool alive, std::uint64_t spawn, float dt,
                bool running, float verticalVelocity = 0, float jumpLoad = 0);
    const GaitState &state() const { return m_state; }
    void reset();

  private:
    GaitState m_state;
    QVector3D m_last;
    std::uint64_t m_spawn = 0;
    bool m_initialized = false, m_grounded = true;
    float m_speed = 0, m_landingTime = -1;
    float m_impact = 0, m_fallSpeed = 0, m_flight = 0;
    bool m_launched = false;
};
struct LegSolution {
    QVector3D knee, ankle;
};
LegSolution solveLeg(QVector3D hip, QVector3D target, float thigh, float shin, QVector3D pole);
using JointPalette = std::array<QMatrix4x4, LocomotionJointCount>;
JointPalette locomotionPalette(const LocomotionRig &rig, const GaitState &state);
JointPalette locomotionPalette(const LocomotionRig &rig, const GaitState &state, QVector3D gunPivot);
float sideStepBlend(QVector3D direction);
QMatrix4x4 locomotionWeaponPose(const LocomotionRig &rig, const GaitState &state, QVector3D pivot);
float jumpViewOffset(const GaitState &state);
QMatrix4x4 viewmodelLocomotion(const GaitState &state);
} // namespace fps::visual
