#pragma once
#include "armkinematics.h"
#include "locomotion.h"
#include "melee.h"
#include <QQuaternion>
#include <algorithm>
#include <array>
#include <cmath>

namespace fps::visual {
struct MeleeGesture {
    QVector3D displacement;
    QQuaternion rotation;
    // Camera-only cropped-arm staging. World gestures keep this exactly zero;
    // the first-person framing helper may lead the virtual shoulder with the
    // cross-body hand. This is not independent anatomical clavicle movement.
    QVector3D viewmodelShoulderLead;
    // Bounded clavicle/shoulder-girdle protraction. Unlike cropped-camera
    // staging this is part of the action in both views: the punching shoulder
    // actually follows the fist, while the two arm segments keep their lengths.
    QVector3D rightShoulderReach;
    // Optional camera guard calibration, not a larger forearm range. World
    // and free-hand arms retain their original zero-centred reference.
    float forearmNeutralDegrees = 0;
    // A real arm-plane swivel, separate from normalized support/left-arm
    // weights. The solver still clamps it to +/-30 degrees.
    float rightElbowSwivelDegrees = 0;
    // The free hand has its own goal and timing. It is not a rigid appendage
    // on the chest and must not follow the knife across the cutting corridor.
    QVector3D offhandDisplacement;
    QQuaternion offhandRotation;
    float offhandReach = 0;
    // Relative chain rotations, not three copies of the wrist's phase.
    float chestYaw = 0;
    float pelvisYaw = 0, spineYaw = 0, bodyPitch = 0, bodyRoll = 0;
    QVector3D hipShift;
    float load = 0, offhandBrace = 0, elbowSwing = 0, intensity = 0;
};

inline float meleeEase(float t) {
    t = std::clamp(t, 0.f, 1.f);
    return t * t * (3.f - 2.f * t);
}

namespace melee_detail {
struct Key {
    double time;
    QVector3D value;
};
// Shape-preserving cubic Hermite curves. Adjoining segments share velocity,
// unlike restarting a smoothstep at every pose. Extrema may brake one axis
// while the other two keep moving through a genuine curved arc.
template <std::size_t N> inline QVector3D curve(const std::array<Key, N> &keys, double seconds) {
    if (seconds <= keys.front().time)
        return keys.front().value;
    if (seconds >= keys.back().time)
        return keys.back().value;
    std::size_t segment = 0;
    while (segment + 2 < N && seconds > keys[segment + 1].time)
        ++segment;
    // Repeated keys are intentional loaded/contact holds. Return their exact
    // authored value, including at boundaries: float-normalized Hermite t can
    // otherwise leave a few subpixel differences between two identical poses.
    if (seconds == keys[segment].time || keys[segment].value == keys[segment + 1].value)
        return keys[segment].value;
    if (seconds == keys[segment + 1].time)
        return keys[segment + 1].value;
    const auto tangent = [&](std::size_t i, int component) {
        if (i == 0 || i + 1 == N)
            return 0.f;
        const double left = keys[i].time - keys[i - 1].time;
        const double right = keys[i + 1].time - keys[i].time;
        const double a = (keys[i].value[component] - keys[i - 1].value[component]) / left;
        const double b = (keys[i + 1].value[component] - keys[i].value[component]) / right;
        if (a * b <= 0)
            return 0.f;
        const double wa = 2 * right + left, wb = right + 2 * left;
        return float((wa + wb) / (wa / a + wb / b));
    };
    const float dt = float(keys[segment + 1].time - keys[segment].time);
    const float t = float((seconds - keys[segment].time) / dt);
    const float t2 = t * t, t3 = t2 * t;
    QVector3D result;
    for (int axis = 0; axis < 3; ++axis)
        result[axis] = (2 * t3 - 3 * t2 + 1) * keys[segment].value[axis] +
                       (t3 - 2 * t2 + t) * dt * tangent(segment, axis) +
                       (-2 * t3 + 3 * t2) * keys[segment + 1].value[axis] +
                       (t3 - t2) * dt * tangent(segment + 1, axis);
    return result;
}
inline QVector3D bodyCurve(double seconds, double windup, double active, double recovery, QVector3D wind,
                           QVector3D drive, QVector3D brake, double lead) {
    // Lead is seconds, never a render-frame count. The torso begins braking
    // while the hand/knife are still accelerating into their terminal arc.
    const double end = windup + active + recovery;
    const double coil = std::clamp(windup * .78 + lead, windup * .30, windup * .98);
    const double push = windup + active * .48 + lead;
    const double stop = windup + active + recovery * .22 + lead * .35;
    const std::array<Key, 6> keys{{{0, {}},
                                   {coil, wind},
                                   {push, drive},
                                   {stop, brake},
                                   {windup + active + recovery * .72, brake * .12f},
                                   {end, {}}}};
    return curve(keys, seconds);
}
} // namespace melee_detail

// The heavy cut visibly brakes for a short, absolute-time beat. All channels,
// including the supporting hand and lower-body load, share these two keys.
// This is not a new damage window or a render-frame-dependent delay.
inline constexpr double CreedThirdPauseSeconds = .120;
inline double creedFirstCoilStart() { return meleeStageSpec(0).windup * .64; }
inline double creedFirstCoilEnd() { return meleeStageSpec(0).windup; }
inline double creedThirdPauseStart() {
    return (meleeDuration(2) - CreedThirdPauseSeconds) * .5;
}
inline double creedThirdPauseEnd() { return creedThirdPauseStart() + CreedThirdPauseSeconds; }
inline double creedThirdFollowThroughTime() {
    const auto &s = meleeStageSpec(2);
    return s.windup + s.active + s.recovery * .16;
}
// Partial late-combo entry has finished before the cutting interval, not at
// the later impact stop; otherwise the stop would still change its pose.
inline double creedThirdEntryEnd() { return meleeStageSpec(2).windup; }

namespace melee_detail {
struct PoseKey {
    double time;
    MeleeGesture value;
    QVector3D angles, offhandAngles;
};
inline PoseKey poseKey(double time, QVector3D displacement, QVector3D angles, QVector3D offhand,
                       QVector3D yaw, QVector3D tilt, QVector3D shift, QVector3D support,
                       float elbow, float influence = 1.f) {
    PoseKey key;
    key.time = time;
    key.angles = angles;
    auto &g = key.value;
    g.displacement = displacement;
    g.offhandDisplacement = offhand;
    g.pelvisYaw = yaw.x();
    g.spineYaw = yaw.y();
    g.chestYaw = yaw.z();
    g.bodyPitch = tilt.x();
    g.bodyRoll = tilt.z();
    g.hipShift = shift;
    g.load = support.x();
    g.offhandBrace = support.y();
    g.elbowSwing = support.z();
    g.rightElbowSwivelDegrees = elbow;
    g.intensity = g.offhandReach = influence;
    key.offhandAngles = {-8.f * g.offhandBrace, -6.f * g.offhandBrace, -5.f * g.offhandBrace};
    return key;
}
inline PoseKey risingReady(double time) {
    // High-right HAND, but the reverse-held BLADE still points down-left.
    // This endpoint must never pre-flip for a third cut that was not requested.
    return poseKey(time, {.020f, .450f, .060f}, {0, 15, -90},
                   {-.095f, .015f, -.165f}, {3, 3, 5}, {-1, 0, .8f},
                   {.014f, 0, -.016f}, {.70f, .72f, .23f}, 8);
}
template <std::size_t N> inline MeleeGesture poseCurve(const std::array<PoseKey, N> &keys, double t) {
    const auto vector = [&](auto value) {
        std::array<Key, N> channel;
        for (std::size_t i = 0; i < N; ++i)
            channel[i] = {keys[i].time, value(keys[i])};
        return curve(channel, t);
    };
    MeleeGesture g;
    g.displacement = vector([](const auto &k) { return k.value.displacement; });
    g.rightShoulderReach = vector([](const auto &k) { return k.value.rightShoulderReach; });
    g.rotation = QQuaternion::fromEulerAngles(vector([](const auto &k) { return k.angles; }));
    g.offhandDisplacement = vector([](const auto &k) { return k.value.offhandDisplacement; });
    g.offhandRotation = QQuaternion::fromEulerAngles(vector([](const auto &k) { return k.offhandAngles; }));
    g.hipShift = vector([](const auto &k) { return k.value.hipShift; });
    const auto yaw = vector([](const auto &k) {
        return QVector3D(k.value.pelvisYaw, k.value.spineYaw, k.value.chestYaw);
    });
    g.pelvisYaw = yaw.x();
    g.spineYaw = yaw.y();
    g.chestYaw = yaw.z();
    const auto tilt = vector([](const auto &k) {
        return QVector3D(k.value.bodyPitch, k.value.bodyRoll, k.value.rightElbowSwivelDegrees);
    });
    g.bodyPitch = tilt.x();
    g.bodyRoll = tilt.y();
    g.rightElbowSwivelDegrees = tilt.z();
    const auto support = vector([](const auto &k) {
        return QVector3D(k.value.load, k.value.offhandBrace, k.value.elbowSwing);
    });
    g.load = support.x();
    g.offhandBrace = support.y();
    g.elbowSwing = support.z();
    const auto influence = vector([](const auto &k) {
        return QVector3D(k.value.intensity, k.value.offhandReach, 0);
    });
    g.intensity = influence.x();
    g.offhandReach = influence.y();
    return g;
}
inline MeleeGesture risingReadyGesture() {
    const auto key = risingReady(0);
    auto result = key.value;
    result.rotation = QQuaternion::fromEulerAngles(key.angles);
    result.offhandRotation = QQuaternion::fromEulerAngles(key.offhandAngles);
    return result;
}
inline MeleeGesture blendGesture(MeleeGesture a, const MeleeGesture &b, float weight) {
    const auto vector = [weight](QVector3D x, QVector3D y) { return x * (1 - weight) + y * weight; };
    const auto scalar = [weight](float x, float y) { return x * (1 - weight) + y * weight; };
    a.displacement = vector(a.displacement, b.displacement);
    a.rotation = QQuaternion::slerp(a.rotation, b.rotation, weight);
    a.viewmodelShoulderLead = vector(a.viewmodelShoulderLead, b.viewmodelShoulderLead);
    a.rightShoulderReach = vector(a.rightShoulderReach, b.rightShoulderReach);
    a.forearmNeutralDegrees = scalar(a.forearmNeutralDegrees, b.forearmNeutralDegrees);
    a.offhandDisplacement = vector(a.offhandDisplacement, b.offhandDisplacement);
    a.offhandRotation = QQuaternion::slerp(a.offhandRotation, b.offhandRotation, weight);
    a.hipShift = vector(a.hipShift, b.hipShift);
    a.pelvisYaw = scalar(a.pelvisYaw, b.pelvisYaw);
    a.spineYaw = scalar(a.spineYaw, b.spineYaw);
    a.chestYaw = scalar(a.chestYaw, b.chestYaw);
    a.bodyPitch = scalar(a.bodyPitch, b.bodyPitch);
    a.bodyRoll = scalar(a.bodyRoll, b.bodyRoll);
    a.load = scalar(a.load, b.load);
    a.offhandBrace = scalar(a.offhandBrace, b.offhandBrace);
    a.elbowSwing = scalar(a.elbowSwing, b.elbowSwing);
    a.rightElbowSwivelDegrees = scalar(a.rightElbowSwivelDegrees, b.rightElbowSwivelDegrees);
    a.intensity = scalar(a.intensity, b.intensity);
    a.offhandReach = scalar(a.offhandReach, b.offhandReach);
    return a;
}
inline MeleeGesture fadeGesture(MeleeGesture g, float weight) {
    g.displacement *= weight;
    g.rotation = QQuaternion::slerp(QQuaternion{}, g.rotation, weight);
    g.viewmodelShoulderLead *= weight;
    g.rightShoulderReach *= weight;
    g.forearmNeutralDegrees *= weight;
    g.offhandDisplacement *= weight;
    g.offhandRotation = QQuaternion::slerp(QQuaternion{}, g.offhandRotation, weight);
    g.hipShift *= weight;
    g.pelvisYaw *= weight;
    g.spineYaw *= weight;
    g.chestYaw *= weight;
    g.bodyPitch *= weight;
    g.bodyRoll *= weight;
    g.load *= weight;
    g.offhandBrace *= weight;
    g.elbowSwing *= weight;
    g.rightElbowSwivelDegrees *= weight;
    g.intensity *= weight;
    g.offhandReach *= weight;
    return g;
}
inline MeleeGesture linkedSlash(int stage, double seconds) {
    const auto &s = meleeStageSpec(stage);
    const double w = s.windup, a = s.active, r = s.recovery, end = meleeDuration(stage);
    if (stage == 1) {
        const std::array<PoseKey, 8> keys{{
            poseKey(0, {}, {}, {}, {}, {}, {}, {}, 0, 0),
            poseKey(w * .80, {-.270f, -.145f, -.100f}, {30, 45, -110},
                    {-.120f, -.065f, -.070f}, {-4, -3, -7}, {2.5f, 0, -2},
                    {-.021f, 0, .006f}, {1, .65f, .18f}, -9),
            poseKey(w, {-.300f, -.140f, -.120f}, {30, 45, -110},
                    {-.145f, -.055f, -.100f}, {-3, -2, -4}, {1, 0, -1},
                    {-.014f, 0, -.008f}, {.95f, .8f, .30f}, -12),
            poseKey(w + a * .30, {-.190f, .050f, -.440f}, {15, 30, -100},
                    {-.155f, -.050f, -.160f}, {6, 3, 4}, {-3, 0, 1.2f},
                    {.025f, 0, -.022f}, {.70f, .95f, .45f}, -4),
            poseKey(w + a * .65, {-.045f, .310f, -.410f}, {0, 15, -90},
                    {-.130f, -.020f, -.175f}, {4, 6, 10}, {-2, 0, 2.2f},
                    {.020f, 0, -.022f}, {.72f, .88f, .34f}, 4),
            poseKey(w + a, {.020f, .420f, -.230f}, {0, 15, -90},
                    {-.105f, .010f, -.170f}, {3, 4, 7}, {-1, 0, 1.2f},
                    {.016f, 0, -.018f}, {.72f, .78f, .26f}, 8),
            risingReady(w + a + r * .35), risingReady(end)}};
        const auto ready = poseCurve(keys, std::min(seconds, end));
        // The authority owns the same short hold/return clock. Do not hold
        // the raised endpoint for the whole old 700 ms combo grace.
        return fadeGesture(ready, float(meleeReturnWeight(seconds)));
    }
    const double pause = creedThirdPauseStart(), resume = creedThirdPauseEnd();
    const auto stopped = [](double t) {
        // The actual contact stop is in the middle of the stroke, at its
        // deepest forward reach. It is not an early high-ready anticipation.
        return poseKey(t, {-.300f, -.020f, -.480f}, {35, 0, 30},
                       {-.170f, -.110f, -.050f}, {-5, -6, -13}, {-2.5f, 0, -2.4f},
                       {-.028f, 0, -.030f}, {.68f, .90f, .40f}, -25);
    };
    const std::array<PoseKey, 10> keys{{
        risingReady(0),
        poseKey(w * .38, {-.040f, .390f, -.020f}, {20, 8, -35},
                {-.135f, -.030f, -.115f}, {0, 1, 3}, {-1.2f, 0, .1f},
                {.002f, 0, -.017f}, {.80f, .86f, .32f}, -2),
        poseKey(w, {-.140f, .230f, -.160f}, {60, 0, 30},
                {-.170f, -.090f, -.060f}, {-8, -4, -7}, {-2.5f, 0, -1.8f},
                {-.028f, 0, -.016f}, {.72f, .95f, .45f}, -16),
        poseKey(w + (pause - w) * .48, {-.205f, .165f, -.365f}, {45, 0, 30},
                {-.172f, -.105f, -.052f}, {-7, -5, -11}, {-2.5f, 0, -2.2f},
                {-.028f, 0, -.016f}, {.70f, .92f, .43f}, -21),
        stopped(pause), stopped(resume),
        poseKey(resume + (creedThirdFollowThroughTime() - resume) * .4, {-.330f, -.080f, -.390f}, {25, 0, 30},
                {-.165f, -.108f, -.055f}, {-4.5f, -5, -11}, {-2.5f, 0, -2.4f},
                {-.026f, 0, -.015f}, {.73f, .85f, .34f}, -28),
        poseKey(creedThirdFollowThroughTime(), {-.410f, -.200f, -.120f}, {10, 0, 25},
                {-.125f, -.070f, -.090f}, {-1, -1, -2}, {-1, 0, -.7f},
                {-.015f, 0, -.008f}, {.62f, .62f, .18f}, -22),
        poseKey(w + a + r * .72, {-.070f, -.040f, -.020f}, {-2, 3, 5},
                {-.030f, -.015f, -.025f}, {-.2f, -.2f, -.4f}, {-.2f, 0, -.15f},
                {-.003f, 0, -.001f}, {.12f, .12f, .03f}, -4, .20f),
        poseKey(end, {}, {}, {}, {}, {}, {}, {}, 0, 0)}};
    return poseCurve(keys, seconds);
}
} // namespace melee_detail

// Hand-authored reconstruction of the public Creed gameplay reference: closed
// flat knuckle punch, broad low-left rising cut, then a braked down-left cut. The
// blade is rigidly attached to this hand goal; none of these rotations spin the
// weapon separately. Lower-body support is inferred, not captured from video.
// The three stages retain their combat clocks. entryLift is the remaining
// contribution of a lowering second-cut endpoint when a new attack starts.
// -1 is a sampler-only default: ordinary first punch, or fully linked third.
// Production passes an explicit [0,1] transition value, including neutral 0.
inline MeleeGesture creedGesture(int stage, double seconds, bool presenting, double entryLift = -1) {
    if (!presenting || stage < 0 || stage > 2 || !std::isfinite(seconds) || seconds < 0 ||
        seconds > meleePresentationDuration(stage) || !std::isfinite(entryLift))
        return {};
    if (stage > 0) {
        auto result = melee_detail::linkedSlash(stage, seconds);
        if (stage == 2 && seconds < meleeStageSpec(2).windup) {
            const float entry = float(entryLift < 0 ? 1 : std::clamp(entryLift, 0., 1.));
            // A late third command may arrive while the second hand is already
            // lowering. Match its WHOLE starting pose, not only wrist height,
            // then gain the ordinary third-cut trajectory before contact.
            const float weight = 1.f - (1.f - entry) *
                (1.f - meleeEase(float(seconds / creedThirdEntryEnd())));
            result = melee_detail::fadeGesture(result, weight);
        }
        return result;
    }
    if (seconds >= meleeDuration(stage))
        return {};
    using melee_detail::PoseKey;
    using melee_detail::poseKey;
    const auto &s = meleeStageSpec(stage);
    const double w = s.windup, a = s.active, r = s.recovery, end = w + a + r;
    // Real anticipation increases the complete rear-to-front travel instead
    // of asking an already extended arm to grow longer. The duplicated full
    // keys stop fist, shoulder, torso and free hand for a short readable coil;
    // shape-preserving tangents make both hold boundaries start at rest.
    const auto coiled = [](double t) {
        auto key = poseKey(t, {.030f, -.018f, .120f}, {-6, 3, -9},
            {-.060f, .040f, -.175f}, {-2, -1, -2}, {1.2f, 0, -.6f},
            {.004f, 0, .012f}, {1, .50f, .15f}, 1.8f);
        key.value.rightShoulderReach = {.004f, -.002f, .030f};
        return key;
    };
    std::array<PoseKey, 9> keys{{
        poseKey(0, {}, {}, {}, {}, {}, {}, {}, 0, 0),
        coiled(creedFirstCoilStart()), coiled(creedFirstCoilEnd()),
        poseKey(w + a * .40, {-.020f, .038f, -.280f}, {-4, -5, -4},
            {-.115f, -.035f, -.065f}, {4, 3, 5}, {-4, 0, 1.2f},
            {-.012f, 0, -.042f}, {.70f, .80f, .40f}, 4.8f),
        poseKey(w + a * .70, {-.045f, .055f, -.480f}, {-3, -7, 0},
            {-.105f, -.025f, -.075f}, {3.5f, 5, 13}, {-6, 0, 1.8f},
            {-.012f, 0, -.042f}, {.64f, .95f, .45f}, 5.4f),
        poseKey(w + a, {-.075f, .070f, -.550f}, {-2, -9, 3},
            {-.080f, -.005f, -.100f}, {1.5f, 2, 4}, {-1.5f, 0, .4f},
            {-.006f, 0, -.020f}, {.80f, .75f, .18f}, 2.16f),
        poseKey(w + a + r * .20, {-.058f, .010f, -.425f}, {3, -5, 5},
            {-.064f, -.004f, -.080f}, {.8f, 1, 2}, {-1, 0, .3f},
            {-.005f, 0, -.015f}, {.64f, .60f, .15f}, 1.8f),
        poseKey(w + a + r * .64, {.018f, -.065f, -.090f}, {1, 2, -5},
            {-.010f, -.001f, -.012f}, {.1f, .2f, .4f}, {-.15f, 0, .04f},
            {-.001f, 0, -.002f}, {.10f, .10f, .025f}, .3f, .15f),
        poseKey(end, {}, {}, {}, {}, {}, {}, {}, 0, 0)}};
    keys[3].value.rightShoulderReach = {-.012f, .010f, -.073f};
    keys[4].value.rightShoulderReach = {-.018f, .015f, -.105f};
    keys[5].value.rightShoulderReach = {-.020f, .018f, -.115f};
    keys[6].value.rightShoulderReach = {-.015f, .010f, -.090f};
    keys[7].value.rightShoulderReach = {-.002f, .002f, -.020f};
    for (auto &key : keys)
        key.offhandAngles.setZ(-8.f * key.value.offhandBrace);
    const auto result = melee_detail::poseCurve(keys, seconds);
    // A new first punch may interrupt the *visual* lowering tail after combo
    // grace has expired. Keep its starting raised pose, then blend onto the
    // ordinary fist windup before the unchanged damaging interval begins.
    const float entry = float(std::clamp(entryLift, 0., 1.)) *
                        (1.f - meleeEase(float(seconds / w)));
    return entry > 0 ? melee_detail::blendGesture(result, melee_detail::risingReadyGesture(), entry)
                     : result;
}

inline QMatrix4x4 meleeHandMotion(const MeleeGesture &gesture, QVector3D pivot, bool firstPerson = true) {
    const float scale = firstPerson ? 1.f : .90f;
    QMatrix4x4 result;
    result.translate(gesture.displacement * scale);
    result.translate(pivot);
    result.rotate(gesture.rotation);
    result.translate(-pivot);
    return result;
}
inline QMatrix4x4 meleeOrient(QVector3D rest, QVector3D point, QVector3D from, QVector3D to) {
    QMatrix4x4 result;
    result.translate(point);
    if (from.lengthSquared() > 1e-9f && to.lengthSquared() > 1e-9f)
        result.rotate(QQuaternion::rotationTo(from, to));
    result.translate(-rest);
    return result;
}

inline JointPalette meleeUpperPalette(const LocomotionRig &rig, JointPalette palette,
                                      const QMatrix4x4 &handMotion, const MeleeGesture &gesture) {
    if (!rig.enabled || !rig.coordinated)
        return palette;
    const float bodyMagnitude =
        std::abs(gesture.pelvisYaw) + std::abs(gesture.spineYaw) + std::abs(gesture.chestYaw) +
        std::abs(gesture.bodyPitch) + std::abs(gesture.bodyRoll) + gesture.hipShift.length() +
        std::abs(gesture.load) + std::abs(gesture.offhandBrace) + gesture.offhandDisplacement.length() +
        std::abs(gesture.offhandReach) + gesture.viewmodelShoulderLead.length() +
        gesture.rightShoulderReach.length() +
        std::abs(gesture.rightElbowSwivelDegrees) +
        (gesture.offhandRotation.isIdentity() ? 0.f : 1.f);
    if (handMotion.isIdentity() && bodyMagnitude < .000001f)
        return palette;
    const auto base = palette;
    const auto &b = rig.bind;
    const QVector3D shift = gesture.hipShift + QVector3D(0, -.037f * gesture.load, 0);
    QMatrix4x4 hips;
    hips.translate(base[1].map(b[1]) + shift);
    hips.rotate(
        QQuaternion::fromEulerAngles(gesture.bodyPitch * .25f, gesture.pelvisYaw, gesture.bodyRoll * .35f));
    hips.translate(-base[1].map(b[1]));
    // A running gait may already use almost all of one leg's reach. A sideways
    // weight transfer must then bend/drop the pelvis a little farther; letting
    // the two-bone solver clamp that ankle instead produces visible foot slide.
    float contactDip = 0;
    for (int side = 0; side < 2; ++side) {
        const int h = side ? 6 : 2, k = h + 1, a = h + 2;
        const auto delta = hips.map(base[h].map(b[h])) - base[a].map(b[a]);
        const float reach = (b[k] - b[h]).length() + (b[a] - b[k]).length() - .00015f;
        const float vertical =
            std::sqrt(std::max(0.f, reach * reach - delta.x() * delta.x() - delta.z() * delta.z()));
        contactDip = std::max(contactDip, delta.y() - vertical);
    }
    if (contactDip > 0) {
        QMatrix4x4 contact;
        contact.translate(0, -contactDip, 0);
        hips = contact * hips;
    }
    palette[1] = hips * base[1];
    QMatrix4x4 lumbar;
    lumbar.translate(base[12].map(b[12]));
    lumbar.rotate(
        QQuaternion::fromEulerAngles(gesture.bodyPitch * .45f, gesture.spineYaw, gesture.bodyRoll * .35f));
    lumbar.translate(-base[12].map(b[12]));
    const auto spine = hips * lumbar;
    palette[12] = spine * base[12];
    QMatrix4x4 chest;
    chest.translate(base[13].map(b[13]));
    chest.rotate(
        QQuaternion::fromEulerAngles(gesture.bodyPitch * .30f, gesture.chestYaw, gesture.bodyRoll * .30f));
    chest.translate(-base[13].map(b[13]));
    chest = spine * chest;
    palette[13] = chest * base[13];
    QMatrix4x4 gaze;
    gaze.translate(base[14].map(b[14]));
    gaze.rotate(QQuaternion::fromEulerAngles(
        -gesture.bodyPitch * .82f, -(gesture.pelvisYaw + gesture.spineYaw + gesture.chestYaw) * .84f,
        -gesture.bodyRoll * .8f));
    gaze.translate(-base[14].map(b[14]));
    palette[14] = chest * gaze * base[14];
    // Keep locomotion's planted/airborne ankles. Attacks add compression and a
    // bounded weight shift, never a second root-motion displacement.
    for (int side = 0; side < 2; ++side) {
        const int h = side ? 6 : 2, k = h + 1, a = h + 2;
        const auto oldHip = base[h].map(b[h]), oldKnee = base[h].map(b[k]);
        const auto oldAnkle = base[a].map(b[a]);
        const auto hip = hips.map(oldHip);
        const auto oldRay = (oldAnkle - oldHip).normalized();
        auto pole = oldKnee - oldHip;
        pole -= oldRay * QVector3D::dotProduct(pole, oldRay);
        if (pole.lengthSquared() < 1e-9f)
            pole = base[h].mapVector({0, 0, -1});
        const auto solved =
            solveLeg(hip, oldAnkle, (b[k] - b[h]).length(), (b[a] - b[k]).length(), hips.mapVector(pole));
        palette[h] = meleeOrient(b[h], hip, b[k] - b[h], solved.knee - hip);
        palette[k] = meleeOrient(b[k], solved.knee, b[a] - b[k], solved.ankle - solved.knee);
        QMatrix4x4 correction;
        correction.translate(solved.ankle - oldAnkle);
        palette[a] = correction * base[a];
        palette[a + 1] = correction * base[a + 1];
        palette[10 + side] = hips * base[10 + side];
    }
    // Both arms use actual two-bone chains. The free palm follows an authored
    // forward/outward goal while its chest-driven shoulder stays attached.
    // Merely rotating the old left forearm lifted it back across the chest.
    const QVector3D leftWrist = base[20].map(b[20]);
    QMatrix4x4 offhandMotion;
    offhandMotion.translate(gesture.offhandDisplacement);
    offhandMotion.translate(leftWrist);
    offhandMotion.rotate(gesture.offhandRotation);
    offhandMotion.translate(-leftWrist);
    ArmKinematicInput supportArm;
    for (int i = 0; i < 3; ++i) {
        supportArm.bind[std::size_t(i)] = b[std::size_t(18 + i)];
        supportArm.base[std::size_t(i)] = base[std::size_t(18 + i)];
    }
    supportArm.shoulderMotion = chest;
    supportArm.handMotion = offhandMotion;
    supportArm.influence = gesture.offhandReach;
    supportArm.elbowSwivelDegrees = -gesture.elbowSwing * 10.f;
    const auto solvedSupport = solveArmKinematics(supportArm);
    for (int i = 0; i < 3; ++i)
        palette[std::size_t(18 + i)] = solvedSupport.palette[std::size_t(i)];
    ArmKinematicInput arm;
    for (int i = 0; i < 3; ++i) {
        arm.bind[std::size_t(i)] = b[std::size_t(15 + i)];
        arm.base[std::size_t(i)] = base[std::size_t(15 + i)];
    }
    QMatrix4x4 viewmodelLead;
    viewmodelLead.translate(gesture.viewmodelShoulderLead + gesture.rightShoulderReach);
    arm.shoulderMotion = viewmodelLead * chest;
    arm.handMotion = handMotion;
    arm.forearmNeutralDegrees = gesture.forearmNeutralDegrees;
    arm.influence = gesture.intensity;
    arm.elbowSwivelDegrees = gesture.rightElbowSwivelDegrees;
    const auto solvedArm = solveArmKinematics(arm);
    for (int i = 0; i < 3; ++i)
        palette[std::size_t(15 + i)] = solvedArm.palette[std::size_t(i)];
    return palette;
}

// Compatibility for custom matrix callers. Staged rendering passes the full
// gesture so hips/chest no longer copy wrist displacement or its contact time.
inline JointPalette meleeUpperPalette(const LocomotionRig &rig, JointPalette palette,
                                      const QMatrix4x4 &handMotion, float chestYaw) {
    MeleeGesture gesture;
    const auto travel = handMotion.map(rig.bind[17]) - rig.bind[17];
    gesture.intensity = std::clamp(std::max(travel.length() / .22f, std::abs(chestYaw) / 12.f), 0.f, 1.f);
    gesture.load = gesture.intensity;
    gesture.offhandBrace = gesture.intensity;
    gesture.offhandReach = gesture.intensity;
    gesture.pelvisYaw = chestYaw * .35f;
    gesture.spineYaw = chestYaw * .38f;
    gesture.chestYaw = chestYaw * .70f;
    gesture.bodyPitch = std::clamp(travel.z() * 18.f, -6.f, 3.f);
    gesture.bodyRoll = -travel.x() * 3.f;
    gesture.hipShift = {std::clamp(travel.x() * .075f, -.030f, .030f), 0,
                        std::clamp(travel.z() * .13f, -.040f, .025f)};
    return meleeUpperPalette(rig, std::move(palette), handMotion, gesture);
}
} // namespace fps::visual
