#pragma once
#include "weapons.h"
#include <optional>

namespace fps {
// Equipment slots are UI bindings, NOT the serialized WeaponKind values.
// Keep four gun magazines intact when inserting the separate melee slot.
inline constexpr int MeleeSlot = 3;
inline int weaponSlot(WeaponKind kind) {
    switch (kind) {
    case WeaponKind::Sniper:
        return 1;
    case WeaponKind::Smg:
        return 2;
    case WeaponKind::Pistol:
        return 4;
    case WeaponKind::Rifle:
        return 5;
    default:
        return 0;
    }
}
inline std::optional<WeaponKind> slotWeapon(int slot) {
    switch (slot) {
    case 1:
        return WeaponKind::Sniper;
    case 2:
        return WeaponKind::Smg;
    case 4:
        return WeaponKind::Pistol;
    case 5:
        return WeaponKind::Rifle;
    default:
        return {};
    }
}
} // namespace fps
