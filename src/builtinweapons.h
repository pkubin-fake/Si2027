#pragma once
#include "mesh.h"
#include <QString>

namespace fps::visual {
struct BuiltinWeapon {
    Mesh mesh;
    QVector3D muzzle, sight, support, rightPalm;
    QString name, error;
    bool ready() const { return !mesh.empty(); }
};
// Fixed, compiled-in CC0/CC-BY resources, not a general glTF/FBX loader.
const BuiltinWeapon &builtinWeapon(WeaponKind kind);
} // namespace fps::visual
