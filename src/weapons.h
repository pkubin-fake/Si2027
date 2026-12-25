#pragma once
#include <array>
#include <cstddef>

namespace fps {
enum class WeaponKind { Sniper, Smg, Rifle, Pistol, Count };
constexpr std::size_t WeaponCount = static_cast<std::size_t>(WeaponKind::Count);
constexpr bool supportsAim(WeaponKind kind) {
    return int(kind) >= 0 && int(kind) < int(WeaponKind::Count) && kind != WeaponKind::Smg;
}
enum class HitPart { None, Head, Chest, Abdomen, Arm, Leg };
struct WeaponSpec {
    const char *name;
    double bulletSpeed, interval;
    int capacity;
    double reloadSeconds, damage, zoom;
};
struct Magazine {
    int ammo = 0;
    double reloadRemaining = 0;
};
bool validWeapon(int kind);
const std::array<WeaponSpec, WeaponCount> &weaponSpecs();
const WeaponSpec &weaponSpec(WeaponKind kind);
std::array<Magazine, WeaponCount> freshMagazines();
double hitDamage(WeaponKind weapon, HitPart part);
const char *hitPartName(HitPart part);
} // namespace fps
