#include "weapons.h"
#include <cmath>
#include <stdexcept>

namespace fps {
bool validWeapon(int kind) {
    return kind >= 0 && kind < static_cast<int>(WeaponCount);
}
const std::array<WeaponSpec, WeaponCount> &weaponSpecs() {
    // Deliberately game-balanced values, not claims about real firearms.
    static const std::array<WeaponSpec, WeaponCount> specs{{
        {"狙击枪", 160, .90, 5, 2.40, 70, 2.0},
        {"冲锋枪", 130, .075, 24, 1.65, 16, 1.0},
        {"步枪", 90, .16, 36, 2.05, 36, 1.5},
        {"手枪", 60, .32, 7, 1.35, 55, 1.0},
    }};
    return specs;
}
const WeaponSpec &weaponSpec(WeaponKind kind) {
    if (!validWeapon(static_cast<int>(kind)))
        throw std::invalid_argument("Invalid weapon");
    return weaponSpecs()[static_cast<std::size_t>(kind)];
}
std::array<Magazine, WeaponCount> freshMagazines() {
    std::array<Magazine, WeaponCount> result{};
    for (std::size_t i = 0; i < result.size(); ++i)
        result[i].ammo = weaponSpecs()[i].capacity;
    return result;
}
double hitDamage(WeaponKind weapon, HitPart part) {
    double multiplier = 0;
    switch (part) {
    case HitPart::Head:
        multiplier = 2;
        break;
    case HitPart::Chest:
        multiplier = 1;
        break;
    case HitPart::Abdomen:
        multiplier = .8;
        break;
    case HitPart::Arm:
        multiplier = .5;
        break;
    case HitPart::Leg:
        multiplier = .4;
        break;
    case HitPart::None:
        break;
    }
    return std::round(weaponSpec(weapon).damage * multiplier) / 5.0;
}
const char *hitPartName(HitPart part) {
    switch (part) {
    case HitPart::Head:
        return "头部";
    case HitPart::Chest:
        return "胸部";
    case HitPart::Abdomen:
        return "腹部";
    case HitPart::Arm:
        return "手臂";
    case HitPart::Leg:
        return "腿部";
    case HitPart::None:
        return "无";
    }
    return "无";
}
} // namespace fps
