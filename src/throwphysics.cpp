#include "throwphysics.h"
#include <limits>
namespace fps {
std::vector<Hitbox> playerHitboxes(const Player &p) {
    auto boxes = targetHitboxes({});
    const double a = p.yaw * Pi / 180, c = std::cos(a), s = std::sin(a);
    for (auto &hit : boxes) {
        const Vec3 local = hit.box.center;
        hit.box.center = p.position + Vec3{c * local.x - s * local.z, local.y, s * local.x + c * local.z};
        hit.box.size = {std::abs(c) * hit.box.size.x + std::abs(s) * hit.box.size.z, hit.box.size.y,
                        std::abs(s) * hit.box.size.x + std::abs(c) * hit.box.size.z};
        if (local.y > LeanPivot)
            hit.box.center =
                hit.box.center +
                rightDirection(p.yaw) * (p.lean * LeanDistance *
                                         std::clamp((local.y - LeanPivot) / (EyeHeight - LeanPivot), 0., 1.));
    }
    return boxes;
}
namespace detail {
std::vector<ThrowCollider> throwColliders(const Map &map, const Snapshot &state) {
    std::vector<ThrowCollider> shapes;
    auto add = [&](Box box, bool body = false, Id player = 0) {
        box.size = box.size + Vec3{2 * ThrowableRadius, 2 * ThrowableRadius, 2 * ThrowableRadius};
        shapes.push_back({box, body, player});
    };
    // Ground continues outside the arena. Only the actual perimeter walls block
    // a projectile; the old tall invisible cage has deliberately been removed.
    const double halfX = map.width / 2 + ThrowableMargin, halfZ = map.depth / 2 + ThrowableMargin;
    if (map.underpass) {
        for (int side : {-1,1}) {
            add({{side*(halfX+2.)/2, -1, 0}, {halfX-2., 2, 2*halfZ}});
            add({{0, -1, side*(halfZ+56.)/2}, {4, 2, halfZ-56.}});
        }
    } else {
        add({{0,-1,0},{2*halfX,2,2*halfZ}});
    }
    for (const auto &box : map.walls)
        add(box);
    for (const auto &t : state.targets)
        if (t.hp > 0)
            for (const auto &hit : targetHitboxes(t.position))
                add(hit.box, true);
    for (const auto &[id, p] : state.players)
        if (p.hp > 0)
            for (const auto &hit : playerHitboxes(p))
                add(hit.box, true, id);
    return shapes;
}
bool throwableOutOfBounds(const Map &map, const Throwable &p) {
    return std::abs(p.position.x) > map.width / 2 + ThrowableMargin ||
           std::abs(p.position.z) > map.depth / 2 + ThrowableMargin || p.position.y < -20 ||
           p.position.y > ThrowableMargin;
}
bool advanceThrowable(Throwable &p, const SkillSpec &spec, const std::vector<ThrowCollider> &shapes) {
    if (p.resting)
        return false;
    p.velocity.y -= Gravity * Step;
    const Vec3 ray = unit(p.velocity);
    double distance = p.velocity.length() * Step;
    const ThrowCollider *hit = nullptr;
    for (const auto &shape : shapes) {
        if (shape.player && shape.player == p.owner)
            continue; // The side-hand launch must not collide with its owner's body.
        if (auto d = rayBox(p.position, ray, shape.box, distance); d && (!hit || *d < distance - 1e-8)) {
            distance = *d;
            hit = &shape;
        }
    }
    p.position = p.position + ray * distance;
    if (!hit)
        return false;
    if(spec.effect==SkillEffect::Flash && !p.firstImpactSeen){
        p.firstImpactSeen=true;
        p.fuse=std::max(.6,p.fuse);
    }
    Vec3 normal = ray * -1;
    double best = std::numeric_limits<double>::max();
    const double pos[] = {p.position.x, p.position.y, p.position.z};
    const double center[] = {hit->box.center.x, hit->box.center.y, hit->box.center.z};
    const double size[] = {hit->box.size.x, hit->box.size.y, hit->box.size.z};
    for (int axis = 0; axis < 3; ++axis)
        for (int sign : {-1, 1}) {
            Vec3 n{axis == 0 ? double(sign) : 0, axis == 1 ? double(sign) : 0, axis == 2 ? double(sign) : 0};
            const double d = std::abs(pos[axis] - center[axis] - sign * size[axis] / 2);
            if (dot(n, ray) < 0 && d < best) {
                normal = n;
                best = d;
            }
        }
    p.position = p.position + normal * .001;
    const bool landed = normal.y > .5 && !hit->body;
    const double incoming = dot(p.velocity, normal);
    const Vec3 tangent = p.velocity - normal * incoming;
    // Ground loses much more energy than a wall impact: separate bounce from slide.
    const Vec3 response = landed
                              ? tangent * spec.groundRetention - normal * (incoming * spec.groundRestitution)
                              : (p.velocity - normal * (2 * incoming)) * .35;
    if ((hit->body && spec.effect == SkillEffect::Explosion) || (landed && dot(response, normal) < .45)) {
        p.resting = true;
        p.velocity = {};
    } else
        p.velocity = response;
    return landed;
}
} // namespace detail
ThrowPlan planThrow(const Map &map, const Snapshot &, const Player &player, const SkillSpec &spec) {
    const Vec3 eye = eyePosition(map, player);
    const Vec3 forward = direction(player.yaw, 0), right = rightDirection(player.yaw);
    // Sweep from eye to hand against inflated walls: the side-hand origin must
    // never appear on the far side of a thin wall, including while leaning.
    const Vec3 offset = right * (player.low?.23:.125) + direction(player.yaw,player.pitch)*(player.low?.41:.55) + Vec3{0,player.low?-.56:.025,0};
    double handDistance = offset.length();
    const Vec3 handRay = unit(offset);
    for (auto wall : map.walls) {
        wall.size = wall.size + Vec3{2 * ThrowableRadius, 2 * ThrowableRadius, 2 * ThrowableRadius};
        if (auto d = rayBox(eye, handRay, wall, handDistance))
            handDistance = std::max(0., *d - .005);
    }
    ThrowPlan plan;
    plan.origin = eye + handRay * handDistance;
    plan.origin.x = std::clamp(plan.origin.x, -map.width / 2 + ThrowableRadius + .01,
                               map.width / 2 - ThrowableRadius - .01);
    plan.origin.z = std::clamp(plan.origin.z, -map.depth / 2 + ThrowableRadius + .01,
                               map.depth / 2 - ThrowableRadius - .01);
    plan.origin.y = std::max(ThrowableRadius + .01, plan.origin.y);
    const double angle = std::clamp(player.pitch + spec.pitchOffset, -65., 75.) * Pi / 180;
    const double speed=spec.speed*(player.low?.61:1.);
    const double vertical = speed * std::sin(angle) +
                            (spec.throwStyle == ThrowStyle::ShortLob ? spec.verticalLift*(player.low?.63:1.) : 0);
    const double horizontal = speed * std::cos(angle);
    // Free-flight first-ground time, including the integrator's half-step term.
    // Neither map size, aim-ray hits nor remaining fuse can shorten the throw.
    const double vy = vertical - .5 * Gravity * Step;
    plan.flightSeconds =
        (vy + std::sqrt(vy * vy + 2 * Gravity * (plan.origin.y - ThrowableRadius))) / Gravity;
    // Use a small inward component so the side-hand path meets the forward
    // centerline on flat ground. Preserve horizontal launch magnitude rather than adding side force.
    const double inward =
        std::clamp(-dot(plan.origin - eye, right) / plan.flightSeconds, -.99 * horizontal, .99 * horizontal);
    const double along = std::sqrt(std::max(0., horizontal * horizontal - inward * inward));
    plan.velocity = forward * along + right * inward + Vec3{0, vertical, 0};
    plan.target = plan.origin + plan.velocity * plan.flightSeconds +
                  Vec3{0, -.5 * Gravity * plan.flightSeconds * (plan.flightSeconds + Step), 0};
    return plan;
}
ThrowPreview predictThrow(const Map &map, const Snapshot &state, const Player &player,
                          const SkillSpec &spec) {
    ThrowPreview preview;
    const auto shapes = detail::throwColliders(map, state);
    const auto plan = planThrow(map, state, player, spec);
    Throwable p{0,           player.id,     spec.id,
                plan.origin, plan.velocity, player.primed ? player.heldFuse : spec.fuse,
                false};
    preview.points.push_back(p.position);
    for (int i = 0; i < 600; ++i) {
        p.fuse = std::max(0., p.fuse - Step);
        const auto before = p.velocity;
        const bool landed = detail::advanceThrowable(p, spec, shapes);
        preview.seconds += Step;
        if (landed && !preview.landing) {
            preview.landing = p.position;
            preview.landingSeconds = preview.seconds;
        }
        preview.clipped = detail::throwableOutOfBounds(map, p) ||
                          (spec.effect == SkillEffect::Smoke && p.fuse <= 1e-8 && !landed);
        const bool done = preview.clipped || p.fuse <= 1e-8 || (landed && (spec.effect == SkillEffect::Smoke||spec.effect==SkillEffect::Fire));
        if (i % 3 == 0 || landed || done || dot(before, p.velocity) < 0)
            preview.points.push_back(p.position);
        if (done) {
            preview.explosion = !preview.clipped && spec.effect == SkillEffect::Explosion;
            break;
        }
    }
    return preview;
}
} // namespace fps
