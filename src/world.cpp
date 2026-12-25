#include "world.h"
#include "jeep_collision.h"
#include "district_geometry.h"
#include <limits>
#include <stdexcept>

namespace fps {
#include "outpost_roof_collision.h"
namespace {
bool overlapsFootprint(Vec3 feet, const Box &box) {
    const double x = std::clamp(feet.x, box.center.x - box.size.x / 2, box.center.x + box.size.x / 2);
    const double z = std::clamp(feet.z, box.center.z - box.size.z / 2, box.center.z + box.size.z / 2);
    return std::hypot(feet.x - x, feet.z - z) < PlayerRadius - 1e-8;
}
// Keep the authored treads for the mesh and solid geometry. For players,
// all treads under a capsule must agree on one continuous floor. Derive the
// flight origin from the box so the three translated copies, including their
// wire-decoded versions, cannot diverge from the authority.
constexpr int StairCount = 12;
constexpr double StairRise = .305, StairRun = .30, StairWidth = 1.68;
constexpr double StairFront = StairCount * StairRun;
// Follow the centres of the treads. A player's collision radius is wider
// than a tread and must not lift the feet to the next tread prematurely.
double stairSurface(double depth) {
    return std::clamp(depth / StairRun + .5, 0., double(StairCount)) * StairRise;
}
double playerFloorTop(const Box &box, Vec3 feet) {
    const double top = box.center.y + box.size.y * .5;
    // East/west bypass stairs. The same capsule correction is used on the main flight.
    if (std::abs(box.size.x-.5)<1e-7 && std::abs(box.size.z-3.2)<1e-7 &&
        std::abs(top-box.size.y+3.2)<1e-7 && std::abs(std::abs(box.center.x)-10.)<3.)
        return -3.2 + 3.2 * std::clamp((std::abs(feet.x)-7.+.18)/(6.18-PlayerRadius),0.,1.);
    // Both mirrored towers and both portals use a 12-tread, 6 m modular flight.
    // The leading edge of the player reaches a landing before its centre.
    // Use one plane per flight, even where two or three treads overlap.
    if (std::abs(box.size.z - .50) < 1e-7 &&
        (std::abs(box.size.x - 2.4) < 1e-7 || std::abs(box.size.x - 4.) < 1e-7)) {
        const double base = top - box.size.y;
        const bool shaft = std::abs(base + 3.2) < 1e-7 && std::abs(box.center.x) < 1e-7 &&
                           std::abs(std::abs(box.center.z)-53.) < 3.;
        const bool tower = std::abs(std::abs(box.center.z)-70.) < 3. &&
            ((std::abs(base) < 1e-7 && std::abs(std::abs(box.center.x)-6.5) < 1e-7) ||
             (std::abs(base-3.2) < 1e-7 && std::abs(std::abs(box.center.x)-3.7) < 1e-7));
        if (shaft || tower) {
            const double along = shaft ? std::abs(feet.z)-50. :
                3. + (base > 1. ? -1. : 1.) * (std::abs(feet.z)-70.);
            return base + 3.2 * std::clamp((along + .18) / (6.18 - PlayerRadius), 0., 1.);
        }
    }
    // The capsule reaches the deck before its centre reaches the final
    // step. Only the narrow lip across the stair opening continues the slope.
    if (std::abs(box.size.x - 8.) < 1e-6 && std::abs(box.size.z - 2.) < 1e-6 &&
        std::abs(box.size.y - .20) < 1e-6 && std::abs(top - StairCount * StairRise) < 1e-6 &&
        std::abs(feet.x - (box.center.x - 3.)) < 1. &&
        feet.z > box.center.z + 1.) {
        return stairSurface(StairFront + box.center.z + 1. - feet.z);
    }
    if (std::abs(box.size.z - StairRun) > 1e-6 || std::abs(box.size.x - StairWidth) > 1e-6 ||
        std::abs(box.center.y - box.size.y * .5) > 1e-6)
        return top;
    const double step = std::round(top / StairRise);
    if (step < 1 || step > StairCount || std::abs(top - step * StairRise) > 1e-6)
        return top;
    const double front = box.center.z + (step - .5) * StairRun;
    return stairSurface(front - feet.z);
}
double supportHeight(const Map &map, Vec3 feet) {
    double height = map.terrainBase(feet);
    for (const auto &box : map.walls) {
        const double top = playerFloorTop(box, feet);
        if (top <= feet.y + 1e-7 && overlapsFootprint(feet, box))
            height = std::max(height, top);
    }
    return height;
}
} // namespace
Map Map::training() {
    Map m;
    m.randomSpawns = true;
    m.walls = {{{0, 2.1, -56}, {96, 4.2, 0.6}},
               {{0, 2.1, 56}, {96, 4.2, 0.6}},
               {{-48, 2.1, 0}, {0.6, 4.2, 112}},
               {{48, 2.1, 0}, {0.6, 4.2, 112}},
               {{-8, 1.7, 4}, {12, 3.4, 0.6}},
               {{8, 1.8, -8}, {0.6, 3.6, 14}},
               {{-13, 1.7, -14}, {10, 3.4, 0.6}},
               {{14, 1.1, 9}, {5, 2.2, 2}},
               {{-13, 0.65, 13}, {4, 1.3, 2}},
               {{15, 1.7, -23}, {9, 3.4, 0.6}},
               {{-17, 1.7, -5}, {0.6, 3.4, 9}},
               {{-6, 0.65, -21}, {4, 1.3, 2}},
               // New outer lanes retain normal-sized cover, rather than stretching models.
               {{30, 1.7, -15}, {.6, 3.4, 20}},
               {{36, 1.7, 23}, {14, 3.4, .6}},
               {{26, .65, 39}, {6, 1.3, 3}},
               {{39, 1.7, -38}, {12, 3.4, .6}},
               {{-31, 1.7, -22}, {.6, 3.4, 16}},
               {{-35, 1.7, 15}, {16, 3.4, .6}},
               {{-29, 1.1, 40}, {5, 2.2, 3}},
               {{-39, 1.7, -41}, {12, 3.4, .6}},
               {{0, 1.7, -39}, {18, 3.4, .6}},
               {{17, .65, -45}, {4, 1.3, 3}},
               {{0, 1.7, 38}, {18, 3.4, .6}},
               {{-18, 1.7, 46}, {.6, 3.4, 12}}};
    m.spawns = {{0, 0, 18}, {3, 0, 18},  {-3, 0, 18},  {6, 0, 18},   {-6, 0, 18},
                {0, 0, 22}, {34, 0, 44}, {-34, 0, 44}, {34, 0, -46}, {-34, 0, -46}};
    m.targets = {{0, 0, -3},   {-6, 0, -9},   {3, 0, -18}, {14, 0, -16}, {-17, 0, -21},
                 {32, 0, -33}, {-34, 0, -33}, {30, 0, 35}, {-32, 0, 33}};
    return m;
}
Map Map::industrialOutpost() {
    Map m;
    m.width = 80;
    m.depth = 80;
    m.randomSpawns = false;

    // Broken perimeter: four generous approaches feed a central warehouse
    // and two readable flanking lanes without creating long empty sightlines.
    m.walls = {
        {{-13, 1.25, -19.2}, {18, 2.5, .5}}, {{13, 1.25, -19.2}, {18, 2.5, .5}},
        {{-13, 1.25, 19.2}, {18, 2.5, .5}},  {{13, 1.25, 19.2}, {18, 2.5, .5}},
        {{-23.2, 1.25, -11.5}, {.5, 2.5, 13}}, {{-23.2, 1.25, 11.5}, {.5, 2.5, 13}},
        {{23.2, 1.25, -11.5}, {.5, 2.5, 13}},  {{23.2, 1.25, 11.5}, {.5, 2.5, 13}},

        // Local coordinates measured on the shared warehouse mesh. Frame
        // and lintel stay solid even in the three copies with no door leaf.
        {{-7.30,1.83,5.90},{1.40,3.66,.22}},
        {{-6.00,3.155,5.90},{1.20,1.01,.22}},
        {{-4.15,1.83,5.90},{2.50,3.66,.22}},
        {{0,1.83,5.90},{2.2,3.66,.22}},
        {{3.45,1.83,5.90},{1.1,3.66,.22}},
        {{-.45,.671,5.90},{8.9,1.342,.22}},
        {{-.45,3.233,5.90},{8.9,.854,.22}},
        // Rear arch. The upper courses narrow towards its crown.
        {{-3.45,1.83,-1.90},{9.10,3.66,.22}},
        {{3.45,1.83,-1.90},{1.10,3.66,.22}},
        {{1.165,2.88,-1.90},{.13,1.56,.22}}, {{2.835,2.88,-1.90},{.13,1.56,.22}},
        {{1.325,3.075,-1.90},{.19,1.17,.22}}, {{2.675,3.075,-1.90},{.19,1.17,.22}},
        {{1.52,3.16,-1.90},{.20,1.00,.22}}, {{2.48,3.16,-1.90},{.20,1.00,.22}},
        {{2,3.23,-1.90},{.76,.86,.22}},
        {{-8, 1.83, 2}, {.22, 3.66, 8}},
        {{4.10, 1.83, 0}, {.22, 3.66, 4}},
        {{4.10,1.83,2.55},{.22,3.66,1.1}},
        {{4.10,1.83,5.45},{.22,3.66,1.1}},
        {{4.10,.671,4},{.22,1.342,4}},
        {{4.10,3.233,4},{.22,.854,4}},
        {{-7.28,1.83,-1.12},{.50,3.66,.50}},
    };

    // Closed leaf spans the 1.2 m entrance. Opening rotates its collision AABB
    // inward around the left hinge, so the open leaf still has physical mass.
    m.interactiveDoorWall = int(m.walls.size());
    m.walls.push_back({{-6.01, 1.325, 5.924}, {1.18, 2.65, .12}});

    // Interior pillars and exterior combat cover mirror the approved preview.
    const std::vector<Box> cover = {
        // Support column only; staircase colliders are individual treads below.
        {{2.88, 1.83, -.96}, {.56, 3.66, .56}},
        {{-17, .6, 11}, {5.5, 1.2, 1.2}}, {{-18, .725, 2}, {3.5, 1.45, 1.2}},
        {{-16, .525, -9}, {6, 1.05, 1.2}}, {{17, .6, -5}, {5.5, 1.2, 1.2}},
        {{18, .725, -2}, {3.5, 1.45, 1.2}}, {{16, .525, 9}, {6, 1.05, 1.2}},
        {{-9, .575, 15}, {1.2, 1.15, 5}}, {{9, .575, -15}, {1.2, 1.15, 5}},
    };
    m.walls.insert(m.walls.end(), cover.begin(), cover.end());
    for (double x : {-20.,20.})
        for (double z : {-15.,15.})
            m.walls.push_back({{x,2.4,z},{.26,4.8,.26}});
    const auto stairStart = m.walls.size();

    // Individual treads, 30.5 cm rise. No giant box sealing the stair aisle.
    for (int i = 0; i < StairCount; ++i) {
        const double top = (i + 1) * StairRise;
        m.walls.push_back({{-3, top / 2, StairFront - (i + .5) * StairRun},
                           {StairWidth, top, StairRun}});
    }
    // Landing and mezzanine: leave the stairwell open above the flight.
    m.walls.push_back({{0, 3.56, -1}, {8, .20, 2}});
    m.walls.push_back({{1, 3.56, 1}, {6, .20, 2}});
    // Solid rail colliders match the visible upper-floor guards.
    for (const Box rail : std::vector<Box>{
             {{-4, 4.21, -1}, {.10, 1.1, 2}}, {{4, 4.21, 0}, {.10, 1.1, 4}},
             {{0, 4.21, -2}, {8, 1.1, .10}}, {{1, 4.21, 2}, {6, 1.1, .10}},
             {{-2, 4.21, 1}, {.10, 1.1, 2}}})
        m.walls.push_back(rail);
    // Tight individual prop bounds; pallets are low enough to step over.
    for (const Box prop : std::vector<Box>{
             {{-9.28, .575, 8.20}, {1.04, 1.15, 1.04}},
             {{-8.32, .375, 8.48}, {.64, .75, .64}},
             {{-9.4, .06, 8.32}, {1.34, .12, 1.03}},
             {{3.28, .47, 8.64}, {.60, .94, .60}},
             {{4.16, .505, 8.8}, {.62, 1.01, .62}},
             {{4.88, .47, 7.92}, {.64, .94, .64}},
             {{5.94, .60, 8.80}, {2.20, 1.20, 1.36}}})
        m.walls.push_back(prop);

    // Same eave clearances as the repaired main and instanced meshes.
    // A roof cell inside the mezzanine would lift a walking player onto it.
    for (auto roof : OutpostRoofBoxes) {
        if (roof.center.x < 0) roof.center.x -= .28;
        else roof.center.z += .28;
        m.walls.push_back(roof);
    }
    m.spawns = {{-6, 0, 15.5}, {-11, 0, 15.5}, {-1, 0, 15.5},
                {-19, 0, 15}, {19, 0, 15}, {-19, 0, -15}, {19, 0, -15}};
    m.targets = {{-6, 0, 1.2}, {-3.5, 0, -1.0}, {2.5, 0, 1.0},
                 {-17.5, 0, -6}, {17.5, 0, 7}, {-14, 0, 15}, {14, 0, -15}};
    // Clone the building, stairs, upper floor and individual props, but not
    // outdoor cover. Additional houses have permanently open front entrances.
    std::vector<Box> houseWalls(m.walls.begin()+8,
                               m.walls.begin()+m.interactiveDoorWall);
    houseWalls.push_back(m.walls[std::size_t(m.interactiveDoorWall)+1]);
    houseWalls.insert(houseWalls.end(),m.walls.begin()+stairStart,m.walls.end());
    for (const auto offset : OutpostHouseOffsets) {
        for (auto wall : houseWalls) {
            wall.center = wall.center + offset;
            m.walls.push_back(wall);
        }
        m.targets.push_back(offset + Vec3{-6,0,1.2});
        m.spawns.push_back(offset + Vec3{-6,0,10});
    }
    for (std::size_t i=0; i<8; ++i) {
        auto &wall = m.walls[i];
        if (i<4) {
            wall.center.x = wall.center.x<0 ? -21 : 21;
            wall.center.z = wall.center.z<0 ? -39.2 : 39.2;
            wall.size.x = 34;
        } else {
            wall.center.x = wall.center.x<0 ? -39.2 : 39.2;
            wall.center.z = wall.center.z<0 ? -21 : 21;
            wall.size.z = 34;
        }
    }
    return m;
}
Map Map::industrialRoad() {
    Map m=industrialOutpost();
    m.depth=240;
    // Road X=26.5..33.5 crosses both ends of the original courtyard.
    // Shorten matching visible perimeter sections instead of leaving ghost walls.
    for(const auto i:{1,3}){m.walls[i].center.x=14;m.walls[i].size.x=20;}
    m.walls.insert(m.walls.end(),FieldSceneBoxes.begin(),FieldSceneBoxes.end());
    m.underpass = DistrictTunnel;
    m.walls.insert(m.walls.end(), DistrictBoxes.begin(), DistrictBoxes.end());
    m.spawns={FieldStations[0].center+Vec3{-2.3,0,-.55},FieldStations[1].center+Vec3{2.3,0,.55}};
    return m;
}
std::optional<double> rayBox(Vec3 origin, Vec3 ray, Box box, double limit) {
    double near = 0, far = limit;
    const double o[] = {origin.x, origin.y, origin.z}, d[] = {ray.x, ray.y, ray.z};
    const double c[] = {box.center.x, box.center.y, box.center.z}, s[] = {box.size.x, box.size.y, box.size.z};
    for (int axis = 0; axis < 3; ++axis) {
        const double low = c[axis] - s[axis] / 2, high = c[axis] + s[axis] / 2;
        if (std::abs(d[axis]) < 1e-10) {
            if (o[axis] < low || o[axis] > high)
                return {};
        } else {
            double a = (low - o[axis]) / d[axis], b = (high - o[axis]) / d[axis];
            if (a > b)
                std::swap(a, b);
            near = std::max(near, a);
            far = std::min(far, b);
            if (near > far)
                return {};
        }
    }
    return near;
}
Vec3 rightDirection(double yaw) {
    const double angle = yaw * Pi / 180;
    return {std::cos(angle), 0, std::sin(angle)};
}
double constrainedLean(const Map &map, Vec3 feet, double yaw, double lean) {
    if (!std::isfinite(lean) || !std::isfinite(yaw))
        return 0;
    lean = std::clamp(lean, -1., 1.);
    const double distance = std::abs(lean) * LeanDistance;
    if (distance < 1e-8)
        return 0;
    const Vec3 base = feet + Vec3{0, EyeHeight, 0};
    const Vec3 ray = rightDirection(yaw) * (lean < 0 ? -1 : 1);
    double allowed = distance;
    // Sweep a head-sized volume, not only a zero-width camera ray. This also
    // protects the near clip plane. A thin wall cannot be skipped by a lean.
    for (auto wall : map.walls) {
        wall.size = wall.size + Vec3{2 * HeadRadius, 2 * HeadRadius, 2 * HeadRadius};
        if (auto hit = rayBox(base, ray, wall, allowed))
            allowed = std::max(0., *hit - .005);
    }
    const double origins[] = {base.x, base.z}, directions[] = {ray.x, ray.z};
    const double edges[] = {map.width / 2 - HeadRadius, map.depth / 2 - HeadRadius};
    for (int axis = 0; axis < 2; ++axis)
        if (std::abs(directions[axis]) > 1e-9) {
            const double boundary = directions[axis] > 0 ? edges[axis] : -edges[axis];
            allowed = std::min(allowed, std::max(0., (boundary - origins[axis]) / directions[axis]));
        }
    return lean * std::clamp(allowed / distance, 0., 1.);
}
Vec3 eyePosition(const Map &map, const Player &player) {
    const auto base = player.position + Vec3{0, EyeHeight, 0} +
           rightDirection(player.yaw) *
               (LeanDistance * constrainedLean(map, player.position, player.yaw, player.lean));
    const auto forward = direction(player.yaw, 0);
    double advance = .10;
    for (const auto &wall : map.walls)
        if (auto hit = rayBox(base, forward, wall, advance))
            advance = std::min(advance, std::max(0., *hit - .02));
    return base + forward * advance;
}
Vec3 move(const Map &map, Vec3 feet, const Command &cmd, double seconds) {
    if (!std::isfinite(seconds) || seconds <= 0)
        return feet;
    double x = cmd.strafe, z = cmd.forward;
    const double n = std::hypot(x, z);
    if (n > 1) {
        x /= n;
        z /= n;
    }
    const double a = cmd.yaw * Pi / 180;
    const Vec3 delta{(std::cos(a) * x + std::sin(a) * z) * Speed * seconds, 0,
                     (std::sin(a) * x - std::cos(a) * z) * Speed * seconds};
    auto blocked = [&](Vec3 p) {
        for (const auto &b : map.walls) {
            if (b.center.y - b.size.y / 2 >= p.y + PlayerHeight - 1e-7 ||
                playerFloorTop(b, p) <= p.y + 1e-7)
                continue;
            if (overlapsFootprint(p, b))
                return true;
        }
        return false;
    };
    // Substeps keep prediction and authority from tunnelling on unusual frame times.
    const int steps = std::max(1, int(std::ceil(delta.length() / 0.12)));
    auto advance = [&](Vec3 next) {
        if (map.interactiveDoorWall >= 0) {
            const bool supported = std::abs(feet.y - supportHeight(map, feet)) < 1e-6;
            if (supported) {
                double top = map.terrainBase(next);
                for (const auto &b : map.walls) {
                    const double candidate = playerFloorTop(b, next);
                    if (candidate <= feet.y + .32 + 1e-7 && overlapsFootprint(next, b))
                        top = std::max(top, candidate);
                }
                if (top >= feet.y - .34 && top <= feet.y + .32) {
                    Vec3 raised = next;
                    raised.y = top;
                    if (!blocked(raised)) {
                        feet = raised;
                        return;
                    }
                }
            }
        }
        if (!blocked(next)) {
            feet = next;
        } else if (map.depth == 240 && (next.z != feet.z || next.x != feet.x)) {
            // Swept contact with a rising stair surface during an airborne
            // stride. Avoid freezing horizontal motion until the next tick.
            for (const auto &b : map.walls) {
                if ((std::abs(b.size.z-.50)>1e-7 && std::abs(b.size.x-.50)>1e-7) || !overlapsFootprint(next,b))
                    continue;
                const double from = playerFloorTop(b,feet), to = playerFloorTop(b,next);
                if (to <= feet.y || from > feet.y + 1e-7 || to - from > .07)
                    continue;
                auto landed = next;
                landed.y = to;
                if (!blocked(landed)) {
                    feet = landed;
                    return;
                }
            }
        }
    };
    for (int i = 0; i < steps; ++i) {
        Vec3 next = feet;
        next.x =
            std::clamp(next.x + delta.x / steps, -map.width / 2 + PlayerRadius, map.width / 2 - PlayerRadius);
        advance(next);
        next = feet;
        next.z =
            std::clamp(next.z + delta.z / steps, -map.depth / 2 + PlayerRadius, map.depth / 2 - PlayerRadius);
        advance(next);
    }
    return feet;
}
void simulateMovement(const Map &map, Player &p, const Command &command, double seconds) {
    if (!std::isfinite(seconds) || seconds <= 0 || p.hp <= 0)
        return;
    const double dt = std::min(seconds, .1);
    p.grounded = std::abs(p.position.y - supportHeight(map, p.position)) <= 1e-7 && p.verticalVelocity <= 0;
    const bool pressed = command.jump && !p.jumpHeld;
    p.jumpHeld = command.jump;
    // One rising edge commits a jump. Losing the supporting surface cancels the load.
    // Both prediction and the authoritative simulation advance in fixed steps.
    if (!p.grounded)
        p.jumpLoad = 0;
    const bool start = pressed && p.grounded && p.jumpLoad == 0;
    const bool release = p.jumpLoad >= JumpLoadDuration - 1e-8;
    if (!release && (p.jumpLoad > 0 || (start && command.loadJump)))
        p.jumpLoad = std::min(JumpLoadDuration, p.jumpLoad + dt);
    if (release || (start && !command.loadJump)) {
        p.jumpLoad = 0;
        p.verticalVelocity = JumpSpeed;
        p.grounded = false;
    }
    p.position = move(map, p.position, command, dt);
    const double before = p.position.y;
    double after = before + p.verticalVelocity * dt - .5 * PlayerGravity * dt * dt;
    p.verticalVelocity -= PlayerGravity * dt;
    p.grounded = false;
    if (after > before) {
        double ceiling = after;
        for (const auto &box : map.walls) {
            const double bottom = box.center.y - box.size.y / 2;
            if (overlapsFootprint(p.position, box) && before + PlayerHeight <= bottom + 1e-7 &&
                after + PlayerHeight >= bottom)
                ceiling = std::min(ceiling, bottom - PlayerHeight);
        }
        if (ceiling < after) {
            after = ceiling;
            p.verticalVelocity = 0;
        }
    } else {
        double floor = map.terrainBase(p.position);
        for (const auto &box : map.walls) {
            const double top = playerFloorTop(box, p.position);
            if (overlapsFootprint(p.position, box) && before >= top - 1e-7 && after <= top)
                floor = std::max(floor, top);
        }
        if (after <= floor + 1e-7) {
            after = floor;
            p.verticalVelocity = 0;
            p.grounded = true;
        }
    }
    if (!p.grounded)
        p.jumpLoad = 0;
    p.position.y = std::max(map.terrainBase(p.position), after);
    const double target = std::isfinite(command.lean) ? std::clamp(command.lean, -1., 1.) : 0;
    const double next = p.lean + std::clamp(target - p.lean, -LeanRate * dt, LeanRate * dt);
    p.lean = constrainedLean(map, p.position, command.yaw, next);
}
void Map::installTables() {
    if(supply || !underpass || randomSpawns)return;
    const size_t base=walls.size();
    for(const auto &s:spawns) {
        const double facing=s.z>0 ? 1. : -1.;
        const double shift=.75*facing;
        bool placed=false;
        // The inspection spawn is close to stacked crates. Reserve a clear
        // approach as well as checking the tabletop against static geometry.
        for(double offset:{0.,-.85,.85,-1.6,1.6}){
            const Box rack{s+Vec3{shift+offset,.45,2.05*facing},{2.42,.90,1.04}};
            if(terrainBase(rack.center)<-.01)continue;
            const bool blocked=std::any_of(walls.begin(),walls.end(),[&](const Box &box){
                auto d=rack.center-box.center, ext=(rack.size+box.size)*.5;
                return std::abs(d.x)<ext.x+.38 && std::abs(d.z)<ext.z+.38 && std::abs(d.y)<ext.y;
            });
            if(blocked)continue;
            walls.push_back(rack);
            placed=true;
            break;
        }
        if(!placed){walls.resize(base);return;}
    }
    supply=true;
}
World::World(Map map, double duration, std::size_t capacity, SkillCatalog skills, std::uint32_t spawnSeed)
    : m_map(std::move(map)), m_duration(duration), m_capacity(capacity), m_skills(std::move(skills)),
      m_spawnRandom(spawnSeed) {
    if (capacity < 1 || capacity > MaxPlayers || duration < 60 || duration > 1800 ||
        !std::isfinite(duration) || !std::isfinite(m_map.width) || !std::isfinite(m_map.depth) ||
        m_map.width <= 2 * (PlayerRadius + 1) || m_map.depth <= 2 * (PlayerRadius + 1) ||
        m_map.spawns.empty() || !validSkillCatalog(m_skills))
        throw std::invalid_argument("Invalid match settings");
    reset();
}
void World::reset() {
    m_melee.clear();
    m_state.remaining = m_duration;
    m_state.traces.clear();m_state.impacts.clear();
    m_state.bullets.clear();
    m_state.throwables.clear();
    m_state.fields.clear();
    m_state.targets.clear();
    for (std::size_t i = 0; i < m_map.targets.size(); ++i)
        m_state.targets.push_back({Id(i + 1), m_map.targets[i], 100, 0});
    for (auto &[id, p] : m_state.players) {
        const Id ack = p.ack;
        const auto name = p.name;
        const auto appearance = p.appearance;
        const auto loadout = p.skills;
        const auto owned = p.ownedSkills;
        const int coins = p.coins;
        const auto epoch = p.spawnSerial;
        const auto previousSpawn = p.spawn;
        p = {};
        if(m_map.supply)p.weapon=WeaponKind::Pistol;
        p.id = id;
        p.ack = ack;
        p.name = name;
        p.appearance = appearance;
        p.skills = loadout;
        p.ownedSkills = owned;
        p.coins = coins;
        p.spawnSerial = epoch;
        p.spawn = previousSpawn;
        p.hp = 0; // Place everyone afresh; do not treat last round's positions as occupied.
    }
    std::size_t slot = 0;
    for (auto &[id, p] : m_state.players) {
        (void)id;
        if (m_map.randomSpawns)
            placePlayer(p);
        else {
            p.position = p.spawn = m_map.spawns[slot++ % m_map.spawns.size()];
            ++p.spawnSerial;
            p.hp = 100;
            if(m_map.underpass && std::abs(std::abs(p.position.z)-GateStopZ-.55)<.001)p.yaw=gateYaw(p.position.z);
            else if(m_map.duel)p.yaw=id==1?90:-90;
        }
    }
}
bool World::setAppearance(Id player, const std::string &assetId) {
    const auto it = m_state.players.find(player);
    if (it == m_state.players.end() || !validAppearanceId(assetId))
        return false;
    it->second.appearance = assetId;
    return true;
}
Id World::join(const std::string &name) {
    if (m_state.players.size() >= m_capacity || m_state.phase != Phase::Ready)
        return 0;
    Player p;
    p.id = m_nextPlayer++;
    p.name = name;
    placePlayer(p);
    m_state.players.emplace(p.id, p);
    return p.id;
}
Id World::claimDuelSlot(Id slot,const std::string &name){
    if(!m_map.duel || m_capacity!=2 || slot<1 || slot>2)return 0;
    if(auto it=m_state.players.find(slot);it!=m_state.players.end()){
        stop(slot,it->second.ack);it->second.ack=0;it->second.name=name;
        return slot; // Preserve position, health and score across renderer reconnects.
    }
    if(m_state.phase!=Phase::Ready || m_state.players.size()>=2)return 0;
    Player p;p.id=slot;p.name=name;placePlayer(p);
    m_state.players.emplace(slot,p);m_nextPlayer=std::max(m_nextPlayer,slot+1);
    return slot;
}
void World::leave(Id id) {
    if (auto p = m_state.players.find(id); p != m_state.players.end())
        dropHeld(p->second);
    m_state.players.erase(id);
    m_melee.erase(id);
    m_state.bullets.erase(std::remove_if(m_state.bullets.begin(), m_state.bullets.end(),
                                         [id](const Bullet &bullet) { return bullet.owner == id; }),
                          m_state.bullets.end());
    if (m_state.players.empty()) {
        m_state.phase = Phase::Ready;
        reset();
    }
}
void World::acknowledge(Id id, Id sequence) {
    auto p = m_state.players.find(id);
    if (p != m_state.players.end())
        p->second.ack = std::max(p->second.ack, sequence);
}
void World::stop(Id id, Id sequence) {
    acknowledge(id, sequence);
    const auto player = m_state.players.find(id);
    if (player != m_state.players.end()) {
        player->second.jumpHeld = false;
        player->second.jumpLoad = 0;
        player->second.lean = 0;
        player->second.scoped = false;
        cancelMelee(player->second);
        if(player->second.cast<=0){player->second.primed=false;
            player->second.heldSkill.clear();
            player->second.heldFuse = 0;
            player->second.suppressFire = false;
        }
    }
}
bool World::interact(Id id) {
    const auto player = m_state.players.find(id);
    if (m_map.supply && player!=m_state.players.end() && player->second.hp>0 && m_state.phase==Phase::Running) {
        auto &owner=player->second;
        const auto focus=tableFocus(m_map,owner.position,owner.yaw,owner.pitch);
        if(focus.pick>=0) {
            const auto kind=TableOrder[focus.pick];
            auto empty=std::find(owner.primary.begin(),owner.primary.end(),WeaponKind::Count);
            if(!owner.owns(kind) && empty!=owner.primary.end())*empty=kind;
            return true;
        }
    }
    const int index = m_map.interactiveDoorWall;
    if (player == m_state.players.end() || player->second.hp <= 0 ||
        index < 0 || index >= int(m_map.walls.size()))
        return false;
    const auto &p = player->second.position;
    const auto &leaf = m_map.walls[std::size_t(index)];
    if (std::hypot(p.x - leaf.center.x, p.z - leaf.center.z) > 2.7)
        return false;

    // Reject both directions when a living player occupies the swept
    // quarter-disc. Include the person operating the door and its thickness.
    const Box closed{{-6.01, 1.325, 5.924}, {1.18, 2.65, .12}};
    const Box opened{{-6.60, 1.325, 5.334}, {.12, 2.65, 1.18}};
    for (const auto &[otherId, other] : m_state.players) {
        (void)otherId;
        const auto &feet = other.position;
        if (other.hp <= 0 || feet.y >= 2.65 || feet.y+PlayerHeight <= 0)
            continue;
        const double x=feet.x+6.60, z=5.924-feet.z;
        const double u=std::max(0.,x), v=std::max(0.,z);
        const double radius=std::hypot(u,v);
        const double scale=radius>1.18 ? 1.18/radius : 1.;
        if (std::hypot(x-u*scale,z-v*scale) < PlayerRadius+.06-1e-8)
            return false;
    }
    m_map.walls[std::size_t(index)] = m_map.doorOpen ? closed : opened;
    m_map.doorOpen = !m_map.doorOpen;
    return true;
}
bool World::control(const std::string &c) {
    if (c == "start" && (m_state.phase == Phase::Ready || m_state.phase == Phase::Finished) &&
        !m_state.players.empty()) {
        reset();
        m_state.phase = Phase::Running;
        return true;
    }
    if (c == "pause" && m_state.phase == Phase::Running) {
        for (auto &[id, player] : m_state.players) {
            (void)id;
            cancelMelee(player);
        }
        m_state.phase = Phase::Paused;
        return true;
    }
    if (c == "resume" && m_state.phase == Phase::Paused) {
        m_state.phase = Phase::Running;
        return true;
    }
    if (c == "ready") {
        m_state.phase = Phase::Ready;
        reset();
        return true;
    }
    return false;
}
bool World::setDuration(double seconds) {
    if (m_state.phase != Phase::Ready || !std::isfinite(seconds) || seconds < 60 || seconds > 1800)
        return false;
    m_duration = seconds;
    m_state.remaining = seconds;
    return true;
}
std::vector<Hitbox> targetHitboxes(Vec3 feet) {
    // Fixed-pose training humanoid: separate, deliberately simple anatomical boxes.
    // Arms are lateral, so the central chest remains independently targetable.
    return {{{feet + Vec3{0, 1.66, 0}, {.46, .48, .44}}, HitPart::Head},
            {{feet + Vec3{0, 1.23, 0}, {.56, .38, .38}}, HitPart::Chest},
            {{feet + Vec3{0, .91, 0}, {.48, .26, .34}}, HitPart::Abdomen},
            {{feet + Vec3{-.38, 1.22, .10}, {.20, .42, .38}}, HitPart::Arm},
            {{feet + Vec3{.38, 1.22, .10}, {.20, .42, .38}}, HitPart::Arm},
            {{feet + Vec3{-.16, .39, 0}, {.23, .78, .32}}, HitPart::Leg},
            {{feet + Vec3{.16, .39, 0}, {.23, .78, .32}}, HitPart::Leg}};
}
void World::startReload(Player &p) {
    auto &magazine = p.magazines[static_cast<std::size_t>(p.weapon)];
    const auto &spec = weaponSpec(p.weapon);
    if (magazine.ammo < spec.capacity && magazine.reloadRemaining <= 0) {
        magazine.reloadRemaining = spec.reloadSeconds;
        p.scoped = false;
    }
}
void World::shoot(Player &p,const Command& cmd) {
    auto &magazine = p.magazines[static_cast<std::size_t>(p.weapon)];
    if (magazine.ammo <= 0 || magazine.reloadRemaining > 0 || m_state.bullets.size() >= 256)
        return;
    p.cooldown = weaponSpec(p.weapon).interval;
    ++p.shots;
    --magazine.ammo;
    m_state.bullets.push_back(
        {m_nextBullet++, p.id, p.weapon, eyePosition(m_map, p), direction(p.yaw, p.pitch), 120});
    if(p.id==1 && cmd.boardKind && std::getenv("FPS_BOARD_ASSIST") && std::string(std::getenv("FPS_BOARD_ASSIST"))=="1"){
        auto &b=m_state.bullets.back();b.boardId=cmd.boardId;b.boardKind=cmd.boardKind;
    }
    if (magazine.ammo == 0)
        startReload(p);
}
void World::updateWeapon(Player &p, const Command &cmd) {
    p.cooldown = std::max(0., p.cooldown - Step);
    if (!p.primed && p.heldSkill.empty() && validWeapon(static_cast<int>(cmd.weapon)) &&
        (!m_map.supply || p.owns(cmd.weapon)) &&
        (cmd.melee != p.melee || (!cmd.melee && cmd.weapon != p.weapon))) {
        cancelMelee(p);
        p.magazines[static_cast<std::size_t>(p.weapon)].reloadRemaining = 0;
        p.weapon = cmd.weapon;
        p.melee = cmd.melee;
        p.scoped = false;
        p.cooldown = std::max(p.cooldown, meleeSpec().switchLock); // Also preserves an unfinished melee lock.
    }
    if (p.melee) {
        p.scoped = false;
        updateMelee(p, cmd);
        return; // No ammo decrement, automatic reload or gun projectiles in melee mode.
    }
    auto &magazine = p.magazines[static_cast<std::size_t>(p.weapon)];
    if (magazine.reloadRemaining > 0) {
        magazine.reloadRemaining = std::max(0., magazine.reloadRemaining - Step);
        if (magazine.reloadRemaining <= 1e-8) {
            magazine.reloadRemaining = 0;
            magazine.ammo = weaponSpec(p.weapon).capacity;
        }
    }
    if ((cmd.reload && p.heldSkill.empty()) || magazine.ammo == 0)
        startReload(p);
    p.scoped =
        cmd.scoped && supportsAim(p.weapon) && p.heldSkill.empty() && magazine.reloadRemaining <= 0;
    if (cmd.fire && !p.suppressFire && p.heldSkill.empty() && p.cooldown <= 1e-8)
        shoot(p,cmd);
}
void World::cancelMelee(Player &p) {
    p.meleeAttacking = false;
    p.meleeTime = 0;
    p.meleeEntryLift = 0;
    p.meleeStage = 0;
    m_melee.erase(p.id);
    // Deliberately preserve cooldown: switching cannot cancel recovery for a faster attack.
}
void World::updateMelee(Player &p, const Command &cmd) {
    if (p.hp <= 0 || p.primed || !p.heldSkill.empty()) {
        cancelMelee(p);
        return;
    }
    auto &runtime = m_melee[p.id];
    // Only a fresh button edge can request another stage. Input packets
    // may be absent between ticks, so never infer a release from a gap.
    bool clicked = cmd.primaryPressed && !p.suppressFire;
    if (p.meleeAttacking) {
        const double end = meleeDuration(p.meleeStage);
        p.meleeTime = std::min(end, p.meleeTime + Step);
        const int next = (p.meleeStage + 1) % int(meleeSpec().stages.size());
        if(clicked && next && end-p.meleeTime <= MeleeEarlySeconds+1e-9)
            runtime.pendingLink=true;
        if (p.meleeTime + 1e-9 >= end) {
            clicked = (clicked || runtime.pendingLink) && !p.suppressFire;
            runtime.pendingLink=false;
            p.meleeAttacking = false;
            runtime.nextStage = next;
            runtime.comboRemaining = next == 0 ? 0. : meleeSpec().comboGrace;
        } else {
            return; // Never interrupt the current stroke.
        }
        // Accept a fresh edge exactly on the completion tick.
    } else {
        runtime.comboRemaining = std::max(0., runtime.comboRemaining - Step);
    }
    if (p.meleeStage == 1 && p.meleeSerial != 0 && p.meleeTime >= meleeDuration(1))
        p.meleeTime = std::min(meleePresentationDuration(1), p.meleeTime + Step);
    if (clicked && p.cooldown <= 1e-9) {
        const int next = runtime.comboRemaining > 1e-9 ? runtime.nextStage : 0;
        // A timely third click starts from exactly the current second-cut
        // endpoint weight, even if its short return has already begun. A late
        // click restarts the punch; it never revives expired continuation.
        p.meleeEntryLift = (next == 0 || next == 2) && p.meleeStage == 1 && p.meleeSerial != 0
                               ? meleeReturnWeight(p.meleeTime)
                               : 0;
        p.meleeStage = next;
        p.meleeTime = 0;
        p.meleeAttacking = true;
        p.meleeSerial = m_nextMelee++;
        p.cooldown = meleeDuration(p.meleeStage);

        runtime.targets.clear();
        runtime.players.clear();
    }
}
void World::advanceMelee() {
    struct PendingHit {
        Id owner, victim;
        double damage;
    };
    std::vector<PendingHit> playerHits;
    struct TargetHit {
        Id owner, victim;
        double damage;
    };
    std::vector<TargetHit> targetHits;
    for (auto &[id, attacker] : m_state.players) {
        if (!attacker.melee || !attacker.meleeAttacking || attacker.hp <= 0 || attacker.primed ||
            !attacker.heldSkill.empty() || !meleeWindowActive(attacker.meleeStage, attacker.meleeTime))
            continue;
        const auto &spec = meleeStageSpec(attacker.meleeStage);
        auto &runtime = m_melee.at(id);
        const auto origin = eyePosition(m_map, attacker);
        const auto forward = direction(attacker.yaw, attacker.pitch);
        auto contact = [&](const std::vector<Hitbox> &boxes) {
            // Sweep a bounded directional volume against anatomical boxes each
            // fixed server tick, not a zero-width instantaneous client ray.
            for (const auto &hit : boxes) {
                const auto &box = hit.box;
                const Vec3 point{
                    std::clamp(origin.x, box.center.x - box.size.x / 2, box.center.x + box.size.x / 2),
                    std::clamp(origin.y, box.center.y - box.size.y / 2, box.center.y + box.size.y / 2),
                    std::clamp(origin.z, box.center.z - box.size.z / 2, box.center.z + box.size.z / 2)};
                const auto delta = point - origin;
                const double distance = delta.length();
                if (distance > spec.range || distance < .001 ||
                    dot(unit(delta), forward) < std::cos(spec.halfAngleDegrees * Pi / 180))
                    continue;
                bool blocked = false;
                for (const auto &wall : m_map.walls)
                    if (auto d = rayBox(origin, unit(delta), wall, distance); d && *d < distance - .002) {
                        blocked = true;
                        break;
                    }
                if (!blocked)
                    return true;
            }
            return false;
        };
        for (const auto &target : m_state.targets)
            if (target.hp > 0 && !runtime.targets.count(target.id) &&
                contact(targetHitboxes(target.position))) {
                runtime.targets.insert(target.id);
                targetHits.push_back({id, target.id, spec.damage});
            }
        for (const auto &[other, victim] : m_state.players)
            if (other != id && victim.hp > 0 && !runtime.players.count(other) &&
                contact(playerHitboxes(victim))) {
                runtime.players.insert(other);
                playerHits.push_back({id, other, spec.damage});
            }
    }
    // Resolve after every attack has sampled the same post-movement state. This
    // allows simultaneous trades and avoids lower player-ID attack ordering bias.
    for (const auto &hit : targetHits)
        for (auto &target : m_state.targets)
            if (target.id == hit.victim && target.hp > 0) {
                target.hp = std::max(0., target.hp - hit.damage);
                auto &owner = m_state.players.at(hit.owner);
                ++owner.hits;
                owner.lastHitPart = HitPart::None;
                owner.lastDamage = hit.damage;
                impact(hit.owner,target.id,true,target.position+Vec3{0,1.22,0},unit(target.position-owner.position),HitPart::None,hit.damage,target.hp);
                if (target.hp <= 0) {
                    target.respawn = 3;
                    ++owner.kills;
                }
                break;
            }
    for (const auto &hit : playerHits)
        damagePlayer(m_state.players.at(hit.victim), hit.damage, hit.owner, HitPart::None);
}
void World::advanceBullets() {
    std::vector<Bullet> alive;
    for (auto bullet : m_state.bullets) {
        const bool firstVisualSegment = bullet.remaining >= 120. - 1e-8;
        const double travel = std::min(bullet.remaining, weaponSpec(bullet.weapon).bulletSpeed * Step);
        double distance = travel;
        bool stopped = false;
        Target *target = nullptr;
        Player *victim = nullptr;
        HitPart part = HitPart::None;
        for (const auto &wall : m_map.walls)
            if (auto d = rayBox(bullet.position, bullet.ray, wall, distance)) {
                distance = *d;
                stopped = true;
            }
        if (bullet.ray.y < -1e-9) {
            const double floor = -bullet.position.y / bullet.ray.y;
            if (floor >= 0 && floor <= distance) {
                distance = floor;
                stopped = true;
            }
        }
        for (auto &t : m_state.targets)
            if (t.hp > 0)
                for (const auto &hitbox : targetHitboxes(t.position))
                    if (auto d = rayBox(bullet.position, bullet.ray, hitbox.box, distance);
                        d && (*d < distance - 1e-8 || (!stopped && *d <= distance))) {
                        distance = *d;
                        stopped = true;
                        target = &t;
                        part = hitbox.part;
                    }
        for (auto &[id, p] : m_state.players)
            if (id != bullet.owner && p.hp > 0)
                for (const auto &hitbox : playerHitboxes(p))
                    if (auto d = rayBox(bullet.position, bullet.ray, hitbox.box, distance);
                        d && (*d < distance - 1e-8 || (!stopped && *d <= distance))) {
                        distance = *d;
                        stopped = true;
                        target = nullptr;
                        victim = &p;
                        part = hitbox.part;
                    }
        if(firstVisualSegment && bullet.boardKind){
            auto resolve=[&](Vec3 center, Player* p,Target* t){
                victim=p;target=t;part=HitPart::Chest;stopped=true;
                const auto diff=center-bullet.position;distance=diff.length();
                if(distance>1e-6)bullet.ray=unit(diff);
            };
            if(bullet.boardKind==2 && bullet.boardId!=bullet.owner){
                auto it=m_state.players.find(bullet.boardId);
                if(it!=m_state.players.end() && it->second.hp>0)
                    resolve(playerHitboxes(it->second)[1].box.center,&it->second,nullptr);
            }else if(bullet.boardKind==1 && !m_map.duel){
                for(auto &t:m_state.targets)if(t.id==bullet.boardId && t.hp>0)
                    resolve(targetHitboxes(t.position)[1].box.center,nullptr,&t);
            }
        }
        const Vec3 end = bullet.position + bullet.ray * distance;
        double damage = 0;
        if (target) {
            damage = hitDamage(bullet.weapon, part);
            target->hp = std::max(0., std::round((target->hp - damage)*1e6)/1e6);
            const auto shooter = m_state.players.find(bullet.owner);
            if (shooter != m_state.players.end()) {
                auto &p = shooter->second;
                ++p.hits;
                p.lastHitPart = part;
                p.lastDamage = damage;
                if (part == HitPart::Head)
                    ++p.headshots;
                if (target->hp == 0)
                    ++p.kills;
            }
            if (target->hp == 0)
                target->respawn = 3;
        }
        if (victim) {
            damage = hitDamage(bullet.weapon, part);
            damagePlayer(*victim, damage, bullet.owner, part);
        }
        if(target||victim)impact(bullet.owner,target?target->id:victim->id,target!=nullptr,end,bullet.ray,part,damage,target?target->hp:victim->hp);
        // A trace is a short-lived visual event keyed by the projectile.
        // A collision can refine that event but must never create or restart it.
        // Damage and feedback still come from the authoritative simulation.
        if (firstVisualSegment) {
            m_state.traces.push_back({bullet.id, bullet.owner, bullet.position, end, TraceRetentionSeconds,
                                      bool(target || victim), bullet.weapon, part, damage});
        } else if (stopped) {
            const auto event = std::find_if(m_state.traces.begin(),m_state.traces.end(),
                                            [&](const Trace &t) { return t.id == bullet.id; });
            if (event != m_state.traces.end()) {
                event->to = end;
                event->hit = bool(target || victim);
                event->part = part;
                event->damage = damage;
            }
        }
        bullet.position = end;
        bullet.remaining -= distance;
        if (!stopped && bullet.remaining > 1e-8)
            alive.push_back(bullet);
    }
    m_state.bullets = std::move(alive);
    if (m_state.traces.size() > 64)
        m_state.traces.erase(m_state.traces.begin(), m_state.traces.end() - 64);
}
void World::step(const std::map<Id, Command> &commands) {
    ++m_state.tick;
    if (m_state.phase != Phase::Running)
        return;
    m_state.remaining = std::max(0.0, m_state.remaining - Step);
    if (m_state.remaining <= 1e-8) {
        m_state.remaining = 0;
        m_state.phase = Phase::Finished;
        for (auto &[id, player] : m_state.players) {
            (void)id;
            cancelMelee(player);
        }
        return;
    }
    for (auto &t : m_state.targets)
        if (t.hp <= 0) {
            t.respawn = std::max(0.0, t.respawn - Step);
            if (t.respawn <= 1e-8) {
                t.respawn = 0;
                t.hp = 100;
            }
        }
    auto &fx=m_state.impacts;
    for(auto &e:fx)e.life-=Step;
    fx.erase(std::remove_if(fx.begin(),fx.end(),[](const Impact&e){return e.life<=0;}),fx.end());
    for (auto &t : m_state.traces)
        t.life -= Step;
    m_state.traces.erase(std::remove_if(m_state.traces.begin(), m_state.traces.end(),
                                        [](const Trace &t) { return t.life <= 0; }),
                         m_state.traces.end());
    for (auto &[id, p] : m_state.players) {
        const auto it = commands.find(id);
        Command cmd;
        cmd.yaw = p.yaw;
        cmd.pitch = p.pitch;
        cmd.jump = p.jumpHeld;
        cmd.lean = p.lean;
        cmd.weapon = p.weapon;
        cmd.scoped = p.scoped;
        cmd.melee = p.melee;
        if (it != commands.end()) {
            cmd = it->second;
            p.ack = cmd.seq;
        }
        if (p.hp <= 0) {
            for (auto &[skill, cd] : p.skillCooldowns) {
                (void)skill;
                cd = std::max(0., cd - Step);
            }
            p.respawn = std::max(0., p.respawn - Step);
            if (p.respawn <= 1e-8) {
                placePlayer(p);
                p.melee = false;
                p.cooldown = 0;
                cancelMelee(p);
            }
            continue; // Never execute an input queued before death on the respawn tick.
        }
        if (it != commands.end()) {
            p.yaw = cmd.yaw;
            p.pitch = std::clamp(cmd.pitch, -85.0, 85.0);
        }
        // Gravity keeps running even when input packets pause, the menu opens,
        // or the player releases capture. Empty ticks never re-arm a held jump.
        simulateMovement(m_map, p, cmd);
        updateSkills(p, cmd);
        updateWeapon(p, cmd);
    }
    advanceMelee();
    advanceBullets();
    advanceSkills();
}
} // namespace fps
