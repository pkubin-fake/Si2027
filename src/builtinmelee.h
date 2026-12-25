#pragma once
#include "mesh.h"
#include <QByteArray>
#include <QString>

namespace fps::visual {
struct BuiltinMelee {
    Mesh mesh;
    QVector3D rightPalm, palmNormal, handDirection;
    QVector3D bladeTip, knucklePoint, knuckleAxis;
    QString name, error;
    bool ready() const { return !mesh.empty(); }
};
// Bounded decoder exposed for malformed-input tests. Runtime only reads the
// compiled :/data/melee/{manifest.json,creed.bfw} whitelist, never a user path.
BuiltinMelee decodeBuiltinMelee(const QByteArray &manifest, const QByteArray &mesh);
const BuiltinMelee &builtinMelee();
} // namespace fps::visual
