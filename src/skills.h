#pragma once
#include <array>
#include <string>
#include <vector>

namespace fps {
// Stable string IDs, not combo-box indexes. Adding a catalog entry needs no UI/slot changes.
enum class SkillEffect { Smoke, Explosion, Fire, Flash };
enum class ThrowStyle { FixedSpeed, ShortLob };
struct SkillSpec {
    std::string id, name, description;
    int price = 0;
    SkillEffect effect = SkillEffect::Smoke;
    // Initial speed (m/s) and angle added to camera pitch (degrees), not an aim-point solver.
    double cooldown = 10, speed = 60, pitchOffset = 0, fuse = 2;
    double radius = 4, duration = 8, damage = 0, fullDamageRadius = .65;
    ThrowStyle throwStyle = ThrowStyle::FixedSpeed;
    // ShortLob adds upward speed after the directional launch; FixedSpeed does not.
    double verticalLift = 0;
    // Ground normal restitution and tangential velocity retention; walls use a separate response.
    double groundRestitution = .35, groundRetention = .35;
};
using SkillCatalog = std::vector<SkillSpec>;
inline constexpr std::array<char, 2> SkillKeys{{'V', 'G'}};
inline constexpr std::size_t SkillSlotCount = SkillKeys.size();
using SkillLoadout = std::array<std::string, SkillSlotCount>;
using SkillTriggers = std::array<bool, SkillSlotCount>;
const SkillCatalog &defaultSkills();
const SkillSpec *findSkill(const SkillCatalog &, const std::string &id);
bool validSkillId(const std::string &id);
bool validSkillCatalog(const SkillCatalog &);
double explosionDamage(const SkillSpec &, double distance);
} // namespace fps
