#include "melee.h"
#include <algorithm>
#include <cmath>
#include <stdexcept>

namespace fps {
const MeleeSpec &meleeSpec() {
    // Retain the active durations. Shorten the lead-in and recovery
    // together to match the new total clip lengths.
    constexpr double second = meleeClipScale(1), third = meleeClipScale(2);
    constexpr double active2 = .14 * MeleeTimeScale, active3 = .16 * MeleeTimeScale;
    static const MeleeSpec spec{{{
                                    {.12 * meleeClipScale(0), .10 * meleeClipScale(0), .24 * meleeClipScale(0), 1.75, 20., 30.},
                                    {.13 * second, active2, .36 * second - active2, 1.95, 55., 35.},
                                    {.22 * third, active3, .46 * third - active3, 2.05, 75., 45.},
                                }}};
    return spec;
}
const MeleeStageSpec &meleeStageSpec(int stage) {
    if (stage < 0 || stage >= int(meleeSpec().stages.size()))
        throw std::out_of_range("Invalid melee combo stage");
    return meleeSpec().stages[std::size_t(stage)];
}
double meleeDuration(int stage) {
    const auto &spec = meleeStageSpec(stage);
    return spec.windup + spec.active + spec.recovery;
}
double meleePresentationDuration(int stage) {
    return meleeDuration(stage) + (stage == 1 ? MeleePoseHoldSeconds + MeleePoseReturnSeconds : 0.);
}
double meleeReturnWeight(double elapsed) {
    if (!std::isfinite(elapsed) || elapsed < 0)
        return 0;
    const double progress = std::clamp(
        (elapsed - meleeDuration(1) - MeleePoseHoldSeconds) / MeleePoseReturnSeconds, 0., 1.);
    return 1 - progress * progress * (3 - 2 * progress);
}
bool meleeWindowActive(int stage, double elapsed) {
    const auto &spec = meleeStageSpec(stage);
    return std::isfinite(elapsed) && elapsed + 1e-9 >= spec.windup &&
           elapsed < spec.windup + spec.active - 1e-9;
}
} // namespace fps
