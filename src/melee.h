#pragma once
#include <array>

namespace fps {
// Shared game timing, not properties read from an untrusted cosmetic model.
// Three stages: flat knuckle punch, broad rising slash, checked descending cut.
// Seconds per authored second, shared by the host and both animation rigs.
inline constexpr double MeleeEarlySeconds = .10;
inline constexpr double MeleeTimeScale = 1.25;
inline constexpr double meleeClipScale(int stage) {
    return stage == 0 ? .90 : MeleeTimeScale / 1.20;
}
struct MeleeStageSpec {
    double windup, active, recovery;
    double range, halfAngleDegrees, damage;
};
struct MeleeSpec {
    std::array<MeleeStageSpec, 3> stages;
    double comboGrace = .18;
    double switchLock = .25;
};
const MeleeSpec &meleeSpec();
const MeleeStageSpec &meleeStageSpec(int stage);
double meleeDuration(int stage);
// The gap is inside the continuation window. Keep the second endpoint
// steady through the gap and ease back to guard before the window closes.
inline constexpr double MeleeLinkPauseSeconds = 0.;
inline constexpr double MeleePoseHoldSeconds = .04;
inline constexpr double MeleePoseReturnSeconds = .14;
double meleePresentationDuration(int stage);
// Remaining second-cut endpoint contribution during its hold/return tail.
// Used by both authority transition metadata and the cosmetic pose sampler.
double meleeReturnWeight(double elapsed);
bool meleeWindowActive(int stage, double elapsed);
} // namespace fps
