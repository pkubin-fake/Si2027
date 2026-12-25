#pragma once
#include "mesh.h"
#include <QString>

namespace fps::visual {
struct WeaponPart {
    QString name;
    int first = 0, count = 0;
};
// Bounded, converted local assets; never loads FBX, code, textures or arbitrary file paths.
struct WeaponAsset {
    Mesh mesh;
    std::vector<WeaponPart> parts;
    QVector3D muzzle, support;
    // Legacy V1 packs did not author an optic. Their retained zoom uses this
    // approximate rail sight line; newer packs may supply a calibrated anchor.
    QVector3D sight{0, .13f, -.02f};
    QString name, error;
    bool addOptic = false;
    bool load(const QString &directory);
    bool ready() const { return !mesh.empty(); }
};
QString rifleDirectory();
QMatrix4x4 weaponPartPose(const QString &part, float reloadProgress, float recoil);
} // namespace fps::visual
