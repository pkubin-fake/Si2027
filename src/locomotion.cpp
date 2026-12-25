#include "locomotion.h"
#include "world.h"
#include <QQuaternion>
#include <algorithm>
#include <cmath>

namespace fps::visual {
namespace {
constexpr float Pi = 3.14159265359f;
// A shorter travel cycle leaves room to flex the knees at game running speed.
// Physics still owns position; this changes only the visual cadence.
constexpr float CycleTravelScale = 1.20f;
float smooth(float x) {
    x = std::clamp(x, 0.f, 1.f);
    return x * x * (3 - 2 * x);
}
float smoother(float x) {
    x = std::clamp(x, 0.f, 1.f);
    return x * x * x * (x * (6 * x - 15) + 10);
}
float strideScale(float speed) {
    return .50f + .50f * smooth((speed - 1.2f) / 3.2f);
}
float travelScale(float speed) {
    return 4.f/3.f + (CycleTravelScale-4.f/3.f)*smooth((speed-1.2f)/3.2f);
}
struct FootCycle {
    float offset = 0, lift = 0, pitch = 0, toe = 0;
};
float hermite(float t, float a, float b, float da, float db) {
    const float t2 = t * t, t3 = t2 * t;
    return (2*t3-3*t2+1)*a + (t3-2*t2+t)*da + (-2*t3+3*t2)*b + (t3-t2)*db;
}
// Running recovery is not a symmetric ankle arc: fold the trailing leg first,
// then bring the knee forward and unfold for the next contact. All joins are C1.
FootCycle runningFootCycle(float phase, float stance) {
    FootCycle foot;
    if (phase < stance) {
        const float t = phase / stance;
        foot.offset = 1 - 2*t;
        foot.pitch = 5*(1-smoother(t/.23f)) - 25*smoother((t-.62f)/.38f);
        foot.toe = 12*smoother((t-.72f)/.28f);
    } else {
        const float t = (phase-stance)/(1-stance);
        const float v = -2*(1-stance)/stance;
        if (t < .22f)
            foot.offset = hermite(t/.22f, -1, -.95f, v*.22f, 2.5f*.22f);
        else if (t < .60f)
            foot.offset = hermite((t-.22f)/.38f, -.95f, -.10f, 2.5f*.38f, 4.f*.38f);
        else if (t < .88f)
            foot.offset = hermite((t-.60f)/.28f, -.10f, 1.08f, 4.f*.28f, 0);
        else
            foot.offset = hermite((t-.88f)/.12f, 1.08f, 1, 0, v*.12f);
        if (t < .20f)
            foot.lift = .132f*smoother(t/.20f);
        else if (t < .55f)
            foot.lift = .132f + (.041f-.132f)*smoother((t-.20f)/.35f);
        else if (t < .82f)
            foot.lift = .041f + (.032f-.041f)*smoother((t-.55f)/.27f);
        else
            foot.lift = .032f*(1-smoother((t-.82f)/.18f));
        // Keep the heel behind the pelvis as the knee folds. This term
        // vanishes with zero slope before the next foot plant.
        foot.offset -= .34f*smooth(t/.24f)*(1-smooth((t-.44f)/.38f));
        foot.pitch = t < .28f ? -25-4*smoother(t/.28f)
                              : -29+34*smoother((t-.28f)/.72f);
        foot.toe = 12*(1-smoother(t/.18f));
    }
    return foot;
}
FootCycle footCycle(float phase, float stance, float lateral, float run) {
    FootCycle foot;
    if (phase < stance) {
        const float contact = phase / stance;
        // Linear travel during contact cancels the root's constant-speed displacement.
        foot.offset = 1 - 2 * contact;
        // Roll from the heel to the ball of the foot; never rotate about the ankle while
        // forgetting the actual sole samples below it.
        const float heel = 1 - smoother(contact / .18f);
        const float push = smoother((contact - .70f) / .30f);
        foot.pitch = 6 * heel - 10 * push;
        foot.toe = 10 * push;
    } else {
        const float t = (phase - stance) / (1 - stance), t2 = t * t, t3 = t2 * t;
        // Cubic Hermite swing has the SAME horizontal derivative as stance at both ends.
        // The old smoothstep swing stopped the foot abruptly at toe-off and heel strike.
        const float tangent = -2 * (1 - stance) / stance;
        foot.offset = -1 + 2 * (3 * t2 - 2 * t3) + tangent * (2 * t3 - 3 * t2 + t);
        const float arc = std::sin(Pi * t);
        foot.lift = arc * arc * (.095f + .10f * run) * (1 - .62f * lateral);
        foot.pitch = -10 + 16 * smoother(t);
        foot.toe = 10 * (1 - smoother(t / .25f));
    }
    foot.pitch *= 1 - .90f * lateral;
    foot.toe *= 1 - lateral;
    return foot;
}
QMatrix4x4 orient(QVector3D origin, QVector3D target, QVector3D before, QVector3D after) {
    QMatrix4x4 matrix;
    matrix.translate(target);
    matrix.rotate(QQuaternion::rotationTo(before.normalized(), after.normalized()));
    matrix.translate(-origin);
    return matrix;
}
QMatrix4x4 pivotRotation(QVector3D pivot, const QQuaternion &rotation) {
    QMatrix4x4 matrix;
    matrix.translate(pivot);
    matrix.rotate(rotation);
    matrix.translate(-pivot);
    return matrix;
}
struct BodyMotion {
    QMatrix4x4 pelvis, spine, chest, head;
    float weight = 0, air = 0, phase = 0, lateral = 0, yaw = 0, dip = 0, run = 1, stride = 1;
    float natural = 0;
};
BodyMotion bodyMotion(const LocomotionRig &rig, const GaitState &state) {
    BodyMotion b;
    b.air = std::clamp(state.air, 0.f, 1.f) * (1 - state.jump);
    b.weight = std::clamp(state.weight, 0.f, 1.f) * (1 - b.air) * (1 - state.jump) + state.carry;
    b.phase = float(std::fmod(
        (state.cycleDistance < 0 ? state.distance : state.cycleDistance) / std::max(rig.stride, .1f), 1.0));
    if (b.phase < 0)
        b.phase += 1;
    b.phase = std::fmod(b.phase + state.phaseOffset, 1.f);
    // Moving jumps finish the supporting stride. Match the next footfall to
    // the first contact sample, then resume the distance-based cycle.
    if (state.carry > 0 && (state.airborne || state.prep > 0)) {
        const float firstContact = state.lead < 0 ? .5f : 0.f;
        const float toeOff = state.lead < 0 ? .21f : .71f;
        if (state.airborne)
            b.phase = state.reach > 0 ? firstContact : toeOff;
        else {
            const float left = float(JumpLoadDuration)*(1-state.prep);
            const float predicted = b.phase + state.speed*left /
                (std::max(.1f,rig.stride)*strideScale(state.speed)*travelScale(state.speed));
            b.phase += std::remainder(toeOff-predicted, 1.f)*smooth(state.prep);
            b.phase -= std::floor(b.phase);
        }
    }
    b.run = state.cycleDistance < 0 ? 1 : smooth((state.speed - 1.2f) / 3.2f);
    b.stride = state.cycleDistance < 0 ? 1 : strideScale(state.speed) * travelScale(state.speed);
    auto direction = state.direction.normalized();
    if (direction.lengthSquared() < .5f)
        direction = {0, 0, -1};
    b.lateral = state.lateral < 0 ? sideStepBlend(direction) : std::clamp(state.lateral, 0.f, 1.f);
    b.natural = rig.coordinated && state.cycleDistance >= 0 ? b.run*(1-b.lateral) : 0;
    // Side-only movement is a separate, forward-facing shuffle. Diagonals keep the run warp.
    const float directionalYaw =
        state.lateral < 0
            ? std::clamp(std::atan2(-direction.x(), std::abs(direction.z()) + .001f) * 180 / Pi, -55.f, 55.f)
            : state.orientation;
    b.yaw = directionalYaw * b.weight * (1 - b.lateral);
    const float cycle = b.phase * 2 * Pi, contact = std::cos(cycle * 2);
    // Pure A/D deliberately has no pelvis translation, roll or yaw, including the first
    // measured step, direction reversals and blend-out. Legs/chest may still articulate.
    const float pelvisWeight = b.weight * (1 - b.lateral);
    b.dip = ((.052f + .018f * b.run) + (.006f + .004f * b.run) * contact) * pelvisWeight +
            .045f * state.landing * (1 - b.lateral) * (1 - state.jump);
    // Keep a flexed landing pose instead of an unreachable long straight leg.
    const float half = std::fmod(b.phase, .5f);
    float runDip;
    // Keep the pelvis high through mid-stance and float. The brief
    // touchdown dip reserves reach for the foot ahead of the body.
    if (half < .085f)
        runDip = .061f - .028f*smoother(half/.085f);
    else if (half < .22f)
        runDip = .033f + .012f*smoother((half-.085f)/.135f);
    else if (half < .36f)
        runDip = .045f - .029f*smoother((half-.22f)/.14f);
    else
        runDip = .016f + .045f*smoother((half-.36f)/.14f);
    b.dip += (runDip - ((.052f+.018f*b.run)+(.006f+.004f*b.run)*contact))*b.weight*b.natural;
    // Backward and diagonal plants have less reach because the torso keeps
    // facing the weapon. Reserve some knee flexion instead of clamping the IK.
    b.dip += b.weight*b.natural*(.030f*std::max(0.f,direction.z())+.025f*std::abs(direction.x()));
    b.dip += .045f*4*b.run*(1-b.run)*b.weight*(1-b.lateral);
    const float sway = std::sin(cycle) * .009f * pelvisWeight;
    const float roll = std::sin(cycle) * 1.6f * pelvisWeight;
    const float hipTwist = std::sin(cycle-.25f)*2.5f*b.weight*b.natural;
    const float flex = state.crouch + state.cushion;
    const float legScale = std::clamp((rig.bind[2] - rig.bind[4]).length() / .81f, .82f, 1.12f);
    b.dip += legScale * ((.078f*state.crouch + .086f*state.cushion)*(1-.84f*state.carry)
                         + (.016f*state.reach - .021f*state.push)*(1-state.carry) + .009f*state.tuck);
    const QVector3D offset{sway, -b.dip, legScale*(.038f*flex*(1-.65f*state.carry) + .009f*state.reach)};
    b.pelvis.translate(rig.bind[1] + offset);
    b.pelvis.rotate(b.yaw+hipTwist, 0, 1, 0);
    b.pelvis.rotate(roll, 0, 0, 1);
    b.pelvis.translate(-rig.bind[1]);
    if (!rig.coordinated)
        return b;
    const float forward = -direction.z();
    const float pitch = -15.f*flex*(1-.65f*state.carry) - 6.f*state.tuck - 2.f*state.reach - 1.f*state.push
                        - 3.f*std::abs(state.lead)*state.jump + (-(2.f + 3.f * b.run) * forward * b.weight + 2.f * b.air) * (1 - b.lateral)
                        // A modest running lean: about four degrees at the chest
                        // after its counter-rotation. Fade with the existing gait
                        // blend, leaving idle, jump and pure strafe unchanged.
                        + (-1.f*forward-2.f*std::max(0.f,forward)+std::sin(cycle*2-.45f)*.7f)*b.weight*b.natural;
    const QVector3D chestOffset = QVector3D(std::sin(cycle) * .008f * b.weight * b.lateral,
                                            std::cos(cycle * 2) * .005f * b.weight * b.lateral, 0);
    b.spine.translate(rig.bind[12] + offset);
    b.spine.rotate(QQuaternion::fromEulerAngles(pitch, b.yaw * .28f-hipTwist*.45f, -roll * .55f));
    b.spine.translate(-rig.bind[12]);
    QMatrix4x4 chestFollow;
    chestFollow.translate(chestOffset);
    b.chest = chestFollow * b.spine *
              pivotRotation(rig.bind[13], QQuaternion::fromEulerAngles(
                                              -pitch * .45f, -b.yaw * .20f,
                                              roll * .30f + std::sin(cycle) * .55f * b.weight * b.lateral));
    const auto chestRotation = QQuaternion::fromRotationMatrix(b.chest.normalMatrix());
    b.head = b.chest *
             pivotRotation(rig.bind[14], QQuaternion::slerp(QQuaternion{}, chestRotation.conjugated(), .80f));
    return b;
}
} // namespace
float sideStepBlend(QVector3D direction) {
    return smooth((.36f - std::abs(direction.normalized().z())) / .22f);
}
QMatrix4x4 locomotionWeaponPose(const LocomotionRig &rig, const GaitState &state, QVector3D pivot) {
    QMatrix4x4 frame;
    if (!rig.coordinated)
        return frame;
    const auto b = bodyMotion(rig, state);
    const float wave = std::sin(b.phase * 2 * Pi);
    frame.translate(b.chest.map(pivot) + QVector3D(0, .004f * std::sin(b.phase * 4 * Pi) * b.weight, 0));
    // Stabilize the weapon relative to facing, without freezing the chest or elbows.
    frame.rotate(
        QQuaternion::fromEulerAngles(.45f * wave * b.weight, .45f * wave * b.weight, .9f * wave * b.weight));
    frame.translate(-pivot);
    return frame;
}
float jumpViewOffset(const GaitState &state) {
    return -.019f*state.crouch - .010f*state.push + .007f*state.tuck
           + .004f*state.reach - .024f*state.cushion;
}
QMatrix4x4 viewmodelLocomotion(const GaitState &state) {
    const float w = std::clamp(state.weight, 0.f, 1.f) * (1 - state.air);
    const float phase =
        float(std::fmod((state.cycleDistance < 0 ? state.distance : state.cycleDistance) / 2.4, 1.0)) * 2 *
        Pi;
    QMatrix4x4 result;
    result.translate(std::sin(phase) * .006f * w, std::cos(phase * 2) * .004f * w + jumpViewOffset(state), 0);
    result.rotate(std::sin(phase) * .45f * w, 0, 0, 1);
    return result; // Arms and gun share this transform; the camera and actual aim do not bob.
}
void Locomotion::reset() {
    *this = Locomotion{};
}
void Locomotion::update(QVector3D position, float yaw, bool grounded, bool alive, std::uint64_t spawn,
                        float dt, bool running, float verticalVelocity, float jumpLoad) {
    if (!std::isfinite(dt) || dt <= 0 || dt > .25f) {
        m_initialized = false;
        return;
    }
    const auto delta = position - m_last;
    // Snapshot corrections, respawns and reconnects must not become giant running strides.
    const bool discontinuity = !m_initialized || spawn != m_spawn || delta.length() > 12.f * dt + .08f;
    m_last = position;
    m_spawn = spawn;
    m_initialized = true;
    if (discontinuity || !alive) {
        m_state = {};
        m_speed = m_impact = m_fallSpeed = m_flight = 0;
        m_launched = false;
        m_landingTime = -1;
        m_grounded = grounded;
        return;
    }
    const float horizontal = QVector3D(delta.x(), 0, delta.z()).length();
    // Simulation/snapshots can advance at 60/30 Hz while rendering at 125 Hz. Filter
    // displacement BEFORE clamping the blend, otherwise alternating 0/9.6 m/s becomes half-running.
    m_speed += (horizontal / dt - m_speed) * (1 - std::exp(-dt * 12));
    const float speed = m_speed;
    m_state.speed = speed;
    const bool moving = running && grounded && speed > .12f;
    const float blend = 1 - std::exp(-dt * 12);
    const float blendWeight = 1 - std::exp(-dt * (moving ? 10.f : 13.f));
    m_state.weight += ((moving ? std::min(speed / 4.8f, 1.f) : 0.f) - m_state.weight) * blendWeight;
    if (running && grounded && horizontal > .000001f) {
        QMatrix4x4 toLocal;
        toLocal.rotate(yaw, 0, 1, 0);
        const auto direction = toLocal.mapVector(QVector3D(delta.x(), 0, delta.z()).normalized());
        m_state.lateral = sideStepBlend(direction);
        const float orientation =
            std::clamp(std::atan2(-direction.x(), std::abs(direction.z()) + .001f) * 180 / Pi, -55.f, 55.f);
        // A backwards reversal must not rotate the waist through a 90-degree running pose.
        // Foot trajectory interpolation and body-orientation interpolation have different jobs.
        m_state.orientation =
            m_state.lateral >= .999f ? 0 : m_state.orientation + (orientation - m_state.orientation) * blend;
        const float before = std::atan2(m_state.direction.x(), -m_state.direction.z());
        const float after = std::atan2(direction.x(), -direction.z());
        const float angle = before + std::remainder(after - before, 2 * Pi) * blend;
        // Normalized-vector lerp can get stuck forever at exactly opposite directions.
        m_state.direction = {std::sin(angle), 0, -std::cos(angle)};
        // Distance, rather than wall-clock time or key state, determines foot contacts.
        m_state.distance += horizontal;
        if (m_state.cycleDistance < 0)
            m_state.cycleDistance = 0;
        m_state.cycleDistance += horizontal / (strideScale(speed) * travelScale(speed));
    }
    m_state.air += ((!grounded && running ? 1.f : 0.f) - m_state.air) * blend;
    if (!m_grounded && grounded && running)
        m_landingTime = 0;
    else if (m_landingTime >= 0)
        m_landingTime += dt;
    if (!grounded || m_landingTime > .8f)
        m_landingTime = -1;
    // Contact starts the compression; it does not teleport the hip downward by the
    // entire landing offset in one frame. A short critically-damped-looking pulse
    // peaks after 55 ms and relaxes, without changing the physics jump trajectory.
    const float impact = std::max(0.f, m_landingTime) / .055f;
    m_state.landing = m_landingTime < 0 ? 0 : impact * std::exp(1 - impact);
    auto &s = m_state;
    s.prep = s.carry = 0;
    s.airborne = running && !grounded;
    const float strideWeight = smooth((speed - .5f) / 3.9f);
    s.crouch = s.push = s.tuck = s.reach = s.jump = s.cushion = 0;
    if (!running) {
        m_flight = m_fallSpeed = m_impact = s.fabric = s.air = s.landing = 0;
        m_launched = false;
        m_landingTime = -1;
    } else if (!grounded) {
        if (m_grounded) {
            m_launched = verticalVelocity > .3f;
            m_flight = m_fallSpeed = 0;
            if (jumpLoad == 0 && s.lead == 0)
                s.lead = smooth(speed / 4.f);
        }
        m_flight += dt;
        m_fallSpeed = std::max(m_fallSpeed, -verticalVelocity);
        // Relative vertical speed gives a phase shared by prediction and remote snapshots.
        // A walk-off has no propulsion. A ceiling hit skips the ascent, without a knee snap.
        const float v = std::clamp(verticalVelocity / float(JumpSpeed), -1.f, 1.f);
        const float blendIn = smooth(m_flight / .13f);
        s.jump = m_launched ? 1.f : blendIn;
        s.push = m_launched ? smooth((v - .51f) / .49f) : 0;
        s.tuck = (m_launched ? 1.f : .32f) * blendIn *
                 smooth((.94f - v) / .79f) * smooth((v + .91f) / .84f);
        s.reach = smooth((-v - .30f) / .65f) * s.jump;
        s.carry = strideWeight * (s.push + s.reach);
    } else {
        if (!m_grounded) {
            m_impact = smooth(m_fallSpeed / float(JumpSpeed));
            if (m_impact > .25f)
                s.air = 0;
            if (m_impact > .25f && strideWeight > 0) {
                s.cycleDistance = 0;
                s.phaseOffset = s.lead < 0 ? .5f : 0;
                s.weight = std::min(speed/4.8f,1.f);
            }
        }
        if (m_landingTime >= 0) {
            const float t = m_landingTime;
            s.jump = m_impact * (1 - smooth(t / .28f));
            s.reach = m_impact * (1 - smooth(t / .085f));
            // Yield immediately on contact, brake to zero speed, then extend more slowly.
            const float brake = std::min(t / .090f, 1.f);
            s.cushion = m_impact * brake * (2 - brake) * (1 - smoother((t - .090f) / .19f));
        }
        if (jumpLoad > 0) {
            const float u = std::clamp(jumpLoad / float(JumpLoadDuration), 0.f, 1.f);
            if (jumpLoad <= Step + .0001 || !s.lead) {
                const float remaining = float(JumpLoadDuration) - jumpLoad;
                const float travel = remaining*speed/(strideScale(speed)*travelScale(speed));
                const float projected = float((s.cycleDistance+travel)/2.36) + s.phaseOffset;
                s.lead = (std::abs(std::remainder(projected-.13f,1.f)) < .25f ? -1.f : 1.f) * strideWeight;
            }
            s.prep = u;
            s.crouch = smooth(u / .52f) * (1 - smooth((u - .52f) / .48f));
            s.push = smooth((u - .64f) / .36f);
            s.jump = std::max(s.jump, smooth(u / .70f));
            s.cushion *= std::max(0.f, 1 - s.crouch - s.push);
            s.reach *= 1 - smooth(u / .5f);
        } else if (s.jump == 0)
            s.lead = 0;
        s.carry = strideWeight * s.jump;
        m_flight = 0;
        m_launched = false;
    }
    const float clothTarget = s.tuck + .4f * s.push - .48f * s.cushion;
    s.fabric += (clothTarget - s.fabric) * (1 - std::exp(-dt * 13));
    if (std::abs(s.fabric) < .0001f) s.fabric = 0;
    m_grounded = grounded;
}
LegSolution solveLeg(QVector3D hip, QVector3D target, float thigh, float shin, QVector3D pole) {
    auto ray = target - hip;
    float d = std::clamp(ray.length(), std::abs(thigh - shin) + .0001f, (thigh + shin) * .99999f);
    ray = ray.lengthSquared() > .000001f ? ray.normalized() : QVector3D(0, -1, 0);
    auto bend = pole - ray * QVector3D::dotProduct(pole, ray);
    if (bend.lengthSquared() < .000001f) {
        const auto alternative = std::abs(ray.x()) < .8f ? QVector3D(1, 0, 0) : QVector3D(0, 0, 1);
        bend = alternative - ray * QVector3D::dotProduct(alternative, ray);
    }
    bend.normalize();
    const float along = (thigh * thigh - shin * shin + d * d) / (2 * d);
    return {hip + ray * along + bend * std::sqrt(std::max(0.f, thigh * thigh - along * along)),
            hip + ray * d};
}
JointPalette locomotionPalette(const LocomotionRig &rig, const GaitState &state) {
    return locomotionPalette(rig, state, {0, 1.36f, -.18f});
}
JointPalette locomotionPalette(const LocomotionRig &rig, const GaitState &state, QVector3D gunPivot) {
    JointPalette result; // QMatrix4x4 defaults to identity, also for old static packs/viewmodels.
    if (!rig.enabled)
        return result;
    const auto motion = bodyMotion(rig, state);
    const float weight = motion.weight, air = motion.air;
    if (weight < .00001f && air < .00001f && state.landing < .00001f && state.jump < .00001f && std::abs(state.fabric) < .0001f)
        return result;
    const float phase = motion.phase, lateral = motion.lateral;
    auto direction = state.direction.normalized();
    if (direction.lengthSquared() < .5f)
        direction = {0, 0, -1};
    const float pelvisYaw = motion.yaw, dip = motion.dip;
    const auto &pelvis = motion.pelvis;
    result[1] = pelvis;
    for (int side = 0; side < 2; ++side) {
        const int thighId = side == 0 ? 2 : 6, shinId = thighId + 1, footId = thighId + 2;
        const auto hip = rig.bind[thighId], knee = rig.bind[shinId], ankle = rig.bind[footId];
        const float u = phase + side * .5f - std::floor(phase + side * .5f);
        const float stance = (.61f - .27f * motion.run) * (1 - lateral) + .64f * lateral - .115f*motion.natural;
        auto cycle = footCycle(u, stance, lateral, motion.run);
        const auto recovery = runningFootCycle(u, stance);
        cycle.offset += (recovery.offset-cycle.offset)*motion.natural;
        cycle.lift += (recovery.lift-cycle.lift)*motion.natural;
        cycle.pitch += (recovery.pitch-cycle.pitch)*motion.natural;
        cycle.toe += (recovery.toe-cycle.toe)*motion.natural;
        if (state.prep > 0 && state.carry > 0 && motion.natural > 0) {
            // Blend the *foot samples* rather than speeding up or reversing the swing.
            // The final supporting foot then travels backward at ground speed.
            const float raw = float(state.cycleDistance / rig.stride) + state.phaseOffset + .5f*side;
            const float timeLeft = (1-state.prep)*float(JumpLoadDuration);
            const float plant = (state.lead < 0 ? .21f : .71f) + .5f*side
                              - timeLeft*state.speed/(rig.stride*motion.stride);
            const auto in = runningFootCycle(raw-std::floor(raw), stance);
            const auto out = runningFootCycle(plant-std::floor(plant), stance);
            const float t = smooth(state.prep/.64f);
            auto blendFoot = [&](float &v, float a, float b) {
                v += (a+(b-a)*t-v)*motion.natural;
            };
            blendFoot(cycle.offset,in.offset,out.offset);
            blendFoot(cycle.lift,in.lift,out.lift);
            blendFoot(cycle.pitch,in.pitch,out.pitch);
            blendFoot(cycle.toe,in.toe,out.toe);
        }
        const float offset = cycle.offset;
        // No root motion: physics and server collision remain the sole owner of position.
        auto target = ankle + direction * (offset * rig.stride * motion.stride * stance * .5f * weight);
        // Centre the forward run's foot placement slightly behind the old
        // target. This permits the thigh to extend behind the hip before
        // recovery, without changing contact velocity or stretching the leg.
        target -= direction*(.049f*weight*motion.natural*std::max(0.f,-direction.z()));
        // The neutral stance turns with the diagonal pelvis. Leaving it in the
        // unturned bind frame consumes one leg's reach before it even swings.
        const auto stanceTurn = pivotRotation(rig.bind[1], QQuaternion::fromAxisAndAngle(0,1,0,pelvisYaw));
        target += (stanceTurn.map(ankle)-ankle)*motion.natural;
        // Keep feet on their own side of the stance, with a low side-step rather than crossing legs.
        const float sideSign = side == 0 ? 1.f : -1.f;
        // With a deliberately fixed pelvis a wide lateral lunge would exceed leg reach
        // and pull BOTH shoes off the floor. Use short, low shuffles instead.
        const float crabX = ankle.x() + sideSign * .025f * weight + direction.x() * offset * .13f * weight;
        const float separatedX = sideSign * std::max(.055f, sideSign * crabX);
        target.setX(target.x() * (1 - lateral) + separatedX * lateral);
        target.setZ(target.z() * (1 - lateral) + ankle.z() * lateral);
        target.setY(ankle.y() + cycle.lift * weight + .13f * air);
        target += QVector3D(0, 0, .12f * air);
        QMatrix4x4 footRotation;
        footRotation.rotate(pelvisYaw * .65f, 0, 1, 0);
        const float longitudinal = direction.z() > 0 ? -1.f : 1.f;
        // A negative rotation around the foot's anatomical right axis lowers
        // the toes (plantarflexion). The old positive angle raised them toward
        // the shin; merely removing it still looked rigid with authored shoes.
        // Derive the axis from each ankle-to-toe direction, not world +X: some
        // weapon poses bake a small body yaw into their bind skeleton.
        footRotation.rotate(cycle.pitch * longitudinal * weight, 1, 0, 0);
        auto toeForward = rig.bind[footId + 1] - ankle;
        toeForward.setY(0);
        if (toeForward.lengthSquared() < .000001f)
            toeForward = {0, 0, -1};
        const auto ankleRight = QVector3D::crossProduct(toeForward.normalized(), {0, 1, 0}).normalized();
        const float lead = state.lead * sideSign;
        const float legLength = (knee - hip).length() + (ankle - knee).length();
        footRotation.rotate(-9.f*air - (14.f*state.push+3.f*state.reach)*(1-state.carry)
                            - (14.f-5.f*lead)*state.tuck, ankleRight);
        float bottom = 100;
        QVector3D support;
        for (const auto &sole : rig.soles[side]) {
            const float y = footRotation.mapVector(sole).y();
            if (y < bottom) { bottom = y; support = sole; }
        }
        // Roll around the supporting heel/forefoot, not around an ankle that
        // drags the contact point horizontally over the floor.
        auto supportCorrection = support-footRotation.mapVector(support);
        supportCorrection.setY(0);
        target += supportCorrection * (weight*motion.natural);
        const float floorY = -bottom + .006f * std::min(1.f, weight + air);
        const float plantedY = ankle.y() + (floorY-ankle.y()+cycle.lift)*weight + .13f*air;
        target.setY(std::max(floorY, std::max(target.y(), floorY)*(1-motion.natural) + plantedY*motion.natural));
        // Foot anchors are sampled from each shoe. Roll around the forefoot,
        // retract the ankles in flight, and open into a staggered running landing.
        target += supportCorrection * ((state.push + state.reach)*(1-state.carry));
        target += direction * (legLength * lead * (.093f*state.tuck + .089f*state.reach*(1-state.carry)));
        target.setZ(target.z() + legLength*.092f*state.tuck);
        const float shoeY = -bottom + .00085f + legLength * (.113f + .022f*lead) * state.tuck;
        target.setY(target.y() + (shoeY - target.y()) * (state.jump-state.carry));
        // Some rest poses place the ankle farther forward. Ease the swinging
        // shoe up by the reach deficit instead of clamping the knee straight.
        // Touchdown and planted frames keep their original ground anchors.
        if (u > stance && weight*motion.natural > 0) {
            const auto delta = target - pelvis.map(hip);
            const float limit = legLength - .005f;
            const float dy = std::sqrt(std::max(0.f, limit*limit-delta.x()*delta.x()-delta.z()*delta.z()));
            const float deficit = -delta.y()-dy;
            const float ease = .5f*(deficit+std::sqrt(deficit*deficit+.000004f));
            const float window = smooth((u-stance)/.04f)*smooth((1-u)/.022f);
            target.setY(target.y()+weight*motion.natural*window*ease);
        }
        const auto restRay = (ankle - hip).normalized();
        auto restPole = knee - hip - restRay * QVector3D::dotProduct(knee - hip, restRay);
        restPole = restPole.lengthSquared() > .000001f ? restPole.normalized() : QVector3D(0, 0, -1);
        const auto poleRotation = QQuaternion::rotationTo(restPole, QVector3D(0, 0, -1));
        const auto pole = pelvis.mapVector(
            QQuaternion::slerp(QQuaternion{}, poleRotation, smooth(std::min(1.f, weight * 2 + air + state.jump)))
                .rotatedVector(restPole));
        const auto solved =
            solveLeg(pelvis.map(hip), target, (knee - hip).length(), (ankle - knee).length(), pole);
        result[thighId] = orient(hip, pelvis.map(hip), knee - hip, solved.knee - pelvis.map(hip));
        result[shinId] = orient(knee, solved.knee, ankle - knee, solved.ankle - solved.knee);
        QMatrix4x4 foot;
        foot.translate(solved.ankle);
        foot *= footRotation;
        foot.translate(-ankle);
        result[footId] = foot;
        // The ball/toes flex during push-off rather than moving as one rigid block with the shoe.
        result[footId + 1] =
            foot * pivotRotation(rig.bind[footId + 1],
                                 QQuaternion::fromAxisAndAngle(1, 0, 0, cycle.toe * longitudinal * weight + 5.f*state.push*(1-state.carry)));
        // A restrained secondary follow layer for skirts, not cloth simulation.
        // Lateral locomotion locks pelvis/waist but must not freeze the garments.
        // The shared delayed sway avoids splitting the centre seam; a small
        // alternating hem flutter remains independent of the torso transforms.
        const float clothPhase = phase * 2 * Pi - .65f;
        const float clothRoll = std::sin(clothPhase) * weight * (2.8f*lateral+.7f*motion.natural);
        const float flutter = std::sin(clothPhase + side * Pi) * .8f * weight * lateral;
        QMatrix4x4 cloth;
        const float follow = .55f+.40f*motion.natural;
        const float hemDrop = std::min(dip*follow, .028f);
        cloth.translate(rig.bind[1] + QVector3D(0, -dip*follow + (dip*follow-hemDrop)*state.jump
                                                + .022f*state.fabric + .010f*weight*motion.natural, 0));
        cloth.rotate(pelvisYaw * .55f, 0, 1, 0);
        const float delayedSwing = std::sin(clothPhase+side*Pi)*5.f;
        const float hemPitch = std::clamp(offset*7.f,-7.f,7.f)*(1-motion.natural)
                               + delayedSwing*motion.natural;
        cloth.rotate(hemPitch * weight * (1 - lateral) + flutter + 4.f*state.fabric, 1, 0, 0);
        cloth.rotate(clothRoll, 0, 0, 1);
        cloth.translate(-rig.bind[1]);
        result[10 + side] = cloth;
    }
    if (rig.coordinated) {
        result[12] = motion.spine;
        result[13] = motion.chest;
        result[14] = motion.head;
        const auto weapon = locomotionWeaponPose(rig, state, gunPivot);
        for (int side = 0; side < 2; ++side) {
            const int h = side == 0 ? 15 : 18, e = h + 1, w = h + 2;
            const auto shoulder = rig.bind[h], elbow = rig.bind[e], wrist = rig.bind[w];
            if (side == 1 && !rig.leftSupport && !rig.dualWield) {
                // A relaxed off-hand is a body child, not a second weapon socket.
                // Forward kinematics preserves shoulder/elbow continuity exactly.
                const float wave = std::sin(phase * 2 * Pi);
                result[h] =
                    motion.chest * pivotRotation(shoulder, QQuaternion::fromEulerAngles(
                                                               wave * weight * 8.f, 0,
                                                               std::cos(phase * 2 * Pi) * weight * 2.f));
                result[e] =
                    result[h] *
                    pivotRotation(elbow, QQuaternion::fromAxisAndAngle(1, 0, 0, (1 - wave) * weight * 3.f));
                result[w] = result[e];
                continue;
            }
            auto movedShoulder = motion.chest.map(shoulder);
            const auto target = weapon.map(wrist);
            const float upper = (elbow - shoulder).length(), lower = (wrist - elbow).length();
            const auto delta = target - movedShoulder;
            // A tiny clavicle adjustment handles the edge of reach without stretching the forearm
            // or leaving the hand behind the weapon. Exported poses keep this adjustment small.
            const float reach = (upper + lower) * .99999f;
            if (delta.length() > reach)
                movedShoulder += delta.normalized() * (delta.length() - reach);
            const auto originalRay = (wrist - shoulder).normalized();
            auto pole = elbow - shoulder - originalRay * QVector3D::dotProduct(elbow - shoulder, originalRay);
            if (pole.lengthSquared() < .00001f)
                pole = {side == 0 ? 1.f : -1.f, -1, 0};
            const auto solved =
                solveLeg(movedShoulder, target, upper, lower, motion.chest.mapVector(pole.normalized()));
            result[h] = orient(shoulder, movedShoulder, elbow - shoulder, solved.knee - movedShoulder);
            result[e] = orient(elbow, solved.knee, wrist - elbow, target - solved.knee);
            result[w] = weapon; // Same current-frame transform for grip, palm and fingers: no one-frame lag.
        }
    }
    return result;
}
} // namespace fps::visual
