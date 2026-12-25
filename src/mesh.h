#pragma once
#include "world.h"
#include <QMatrix4x4>
#include <QString>
#include <QVector3D>
#include <vector>

namespace fps::visual {
struct Vertex {
    float position[3], normal[3], color[3];
    float uv[2]{};
    // Weapons: metallic, roughness, atlas weight. BFSCENE2: ambient occlusion,
    // baked sun visibility, negative surface ID; V1 keeps the vertex-color path.
    float surface[3]{0, .65f, 0};
};
using Mesh = std::vector<Vertex>;
Mesh cube();
Mesh cylinder();
Mesh sphere();
Mesh hemisphere();
Mesh throwable(SkillEffect effect);
Mesh heldThrowable(SkillEffect effect, bool primed = false);
Mesh weapon(WeaponKind kind, bool hands);
Mesh weaponHands(WeaponKind kind);
// Small gun-local pieces used behind a private character viewmodel: tapered
// shoulder entries for every firearm and a real second support hand for pistol.
Mesh weaponCharacterFill(WeaponKind kind);
Mesh meleeHands();
Mesh meleeGlove();
Mesh meleeGuardHand();
Mesh soldierMeleeUpper();
// Canonical weapon-space sight anchor and muzzle; +Y is up and -Z is forward.
QVector3D weaponSight(WeaponKind kind);
QVector3D weaponMuzzle(WeaponKind kind);
Mesh soldier(WeaponKind kind = WeaponKind::Rifle, const Mesh *gunOverride = nullptr);
Mesh soldierLow();
Mesh soldierLower();
Mesh soldierUpper(WeaponKind kind = WeaponKind::Rifle, std::optional<SkillEffect> held = {},
                  const Mesh *gunOverride = nullptr);
QMatrix4x4 upperBodyPose(double lean);
Mesh ground(const Map &map);
Mesh scenery(const Map &map);
bool loadSceneMesh(const QString &path, Mesh &scene, Mesh &door, QString *error = nullptr);
void append(Mesh &out, const Mesh &in, const QMatrix4x4 &matrix, QVector3D tint = {1, 1, 1});
QMatrix4x4 transform(QVector3D position, QVector3D scale = {1, 1, 1});
QMatrix4x4 segment(QVector3D from, QVector3D to, float radius);
} // namespace fps::visual
