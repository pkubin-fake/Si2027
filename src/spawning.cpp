#include "world.h"
#include <limits>
#include <stdexcept>

namespace fps {
Vec3 World::chooseSpawn(Id player) {
    if(m_map.duel)return m_map.spawns[(player-1)%m_map.spawns.size()];
    if (!m_map.randomSpawns) {
        // Explicit anchors remain useful for authored custom maps and deterministic weapon tests.
        if (const auto old = m_state.players.find(player);
            old != m_state.players.end() && old->second.spawnSerial)
            return old->second.spawn;
        for (auto point : m_map.spawns)
            if (std::none_of(m_state.players.begin(), m_state.players.end(), [&](const auto &entry) {
                    return entry.first != player && entry.second.hp > 0 &&
                           (entry.second.position - point).length() < 2 * PlayerRadius;
                }))
                return point;
        return m_map.spawns.front();
    }
    const double inset = PlayerRadius + 1.;
    const double halfX = m_map.width / 2 - inset, halfZ = m_map.depth / 2 - inset;
    if (halfX <= 0 || halfZ <= 0)
        throw std::runtime_error("Map too small for safe random spawns");
    auto clear = [&](Vec3 p) {
        for (const auto &wall : m_map.walls) {
            if (wall.center.y - wall.size.y / 2 >= PlayerHeight || wall.center.y + wall.size.y / 2 <= 0)
                continue;
            const double x =
                std::clamp(p.x, wall.center.x - wall.size.x / 2, wall.center.x + wall.size.x / 2);
            const double z =
                std::clamp(p.z, wall.center.z - wall.size.z / 2, wall.center.z + wall.size.z / 2);
            if (std::hypot(p.x - x, p.z - z) < PlayerRadius + .4)
                return false;
        }
        for (auto target : m_map.targets)
            if (std::hypot(target.x - p.x, target.z - p.z) < 2)
                return false;
        for (const auto &[id, other] : m_state.players)
            if (id != player && other.hp > 0 &&
                std::hypot(other.position.x - p.x, other.position.z - p.z) < 2 * PlayerRadius + .5)
                return false;
        return true;
    };
    auto quality = [&](Vec3 p) {
        double nearest = std::hypot(m_map.width, m_map.depth), penalty = 0;
        bool exposed = false, hazard = false;
        const Vec3 eye = p + Vec3{0, EyeHeight, 0};
        for (const auto &[id, other] : m_state.players) {
            if (id == player || other.hp <= 0)
                continue;
            const auto delta = eyePosition(m_map, other) - eye;
            const double distance = delta.length();
            nearest = std::min(nearest, distance);
            if (distance < 32) {
                const bool covered = std::any_of(m_map.walls.begin(), m_map.walls.end(), [&](const Box &b) {
                    const auto hit = rayBox(eye, unit(delta), b, distance);
                    return hit && *hit < distance - .1;
                });
                exposed |= !covered;
            }
        }
        for (const auto &projectile : m_state.throwables)
            if (const auto *spec = findSkill(m_skills, projectile.skill);
                spec && spec->effect == SkillEffect::Explosion &&
                (projectile.position - eye).length() < spec->radius + 2)
                hazard = true;
        for (const auto &field : m_state.fields)
            if (field.effect == SkillEffect::Explosion && field.life > 0 &&
                (field.position - p).length() < field.radius + 2)
                hazard = true;
        bool nearPrevious = false;
        if (const auto old = m_state.players.find(player);
            old != m_state.players.end() && old->second.spawnSerial)
            nearPrevious = (p - old->second.spawn).length() < 8;
        const double desired = std::min(18., std::min(m_map.width, m_map.depth) * .18);
        penalty += exposed ? 25 : 0;
        penalty += hazard ? 1000 : 0;
        penalty += nearPrevious ? 8 : 0;
        return std::pair<bool, double>{nearest >= desired && !exposed && !hazard && !nearPrevious,
                                       nearest - penalty};
    };
    std::uniform_real_distribution<double> x(-halfX, halfX), z(-halfZ, halfZ);
    std::optional<Vec3> best;
    double bestScore = -std::numeric_limits<double>::infinity();
    auto consider = [&](Vec3 p) {
        if (!clear(p))
            return false;
        const auto [safe, score] = quality(p);
        if (score > bestScore) {
            best = p;
            bestScore = score;
        }
        return safe;
    };
    // First acceptable candidate preserves randomness instead of always choosing a corner.
    for (int i = 0; i < 256; ++i) {
        const Vec3 point{x(m_spawnRandom), 0, z(m_spawnRandom)};
        if (consider(point))
            return point;
    }
    if (best)
        return *best; // Safety preference is best-effort; geometry/overlap rejection is mandatory.
    for (int row = 0; row < 64; ++row)
        for (int col = 0; col < 64; ++col) {
            const Vec3 point{-halfX + (col + .5) * halfX / 32, 0, -halfZ + (row + .5) * halfZ / 32};
            if (consider(point))
                return point;
        }
    if (best)
        return *best;
    throw std::runtime_error("Map has no unoccupied safe ground spawn");
}
void World::placePlayer(Player &p) {
    if(m_map.supply && !p.owns(p.weapon))p.weapon=WeaponKind::Pistol;
    p.position = chooseSpawn(p.id);
    if(m_map.underpass && std::abs(std::abs(p.position.z)-GateStopZ-.55)<.001) p.yaw=gateYaw(p.position.z);
    else if(m_map.duel)p.yaw=m_map.depth>200?std::atan2(-p.position.x,p.position.z)*180/Pi:(p.id==1?90:-90);
    p.spawn = p.position;
    ++p.spawnSerial;
    p.hp = 100;
    p.respawn = p.verticalVelocity = p.lean = 0;
    p.grounded = true;
    p.jumpHeld = false;
    p.jumpLoad = 0;
    p.magazines = freshMagazines();
}
} // namespace fps
