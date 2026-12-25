#include "mesh.h"
#include "builtinweapons.h"
#include <QDataStream>
#include <QFile>
#include <limits>
#include <QQuaternion>

namespace fps::visual {
namespace {
Vertex vertex(QVector3D p, QVector3D n) {
    return {{p.x(), p.y(), p.z()}, {n.x(), n.y(), n.z()}, {1, 1, 1}};
}
void tri(Mesh &m, QVector3D a, QVector3D b, QVector3D c, QVector3D na, QVector3D nb, QVector3D nc) {
    if (QVector3D::dotProduct(QVector3D::crossProduct(b - a, c - a), na + nb + nc) < 0) {
        std::swap(b, c);
        std::swap(nb, nc);
    }
    m.push_back(vertex(a, na));
    m.push_back(vertex(b, nb));
    m.push_back(vertex(c, nc));
}
void box(Mesh &m, QVector3D p, QVector3D size, QVector3D color) {
    static const auto primitive = cube();
    append(m, primitive, transform(p, size), color);
}
void round(Mesh &m, QVector3D p, QVector3D size, QVector3D color) {
    static const auto primitive = sphere();
    append(m, primitive, transform(p, size), color);
}
void rod(Mesh &m, QVector3D a, QVector3D b, float radius, QVector3D color) {
    static const auto primitive = cylinder();
    append(m, primitive, segment(a, b, radius), color);
}
} // namespace
QMatrix4x4 transform(QVector3D position, QVector3D scale) {
    QMatrix4x4 m;
    m.translate(position);
    m.scale(scale);
    return m;
}
bool loadSceneMesh(const QString &path, Mesh &scene, Mesh &door, QString *error) {
    QFile file(path);
    auto fail = [&](const QString &message) {
        if (error)
            *error = message;
        return false;
    };
    if (!file.open(QIODevice::ReadOnly))
        return fail(file.errorString());
    const auto magic=file.read(8);
    const bool surfaceData=magic==QByteArrayLiteral("BFSCENE2");
    if (!surfaceData && magic != QByteArrayLiteral("BFSCENE1"))
        return fail(QStringLiteral("场景网格格式不兼容"));
    QDataStream input(&file);
    input.setByteOrder(QDataStream::LittleEndian);
    input.setFloatingPointPrecision(QDataStream::SinglePrecision);
    quint32 sceneCount = 0, doorCount = 0;
    input >> sceneCount >> doorCount;
    if (!sceneCount || !doorCount || sceneCount % 3 || doorCount % 3 ||
        (quint64(sceneCount) + doorCount) > quint64(std::numeric_limits<int>::max()) / sizeof(Vertex))
        return fail(QStringLiteral("场景网格顶点数量无效"));
    if (file.size() != 16 + (qint64(sceneCount) + doorCount) * (surfaceData?12:9) * qint64(sizeof(float)))
        return fail(QStringLiteral("场景网格文件长度无效"));
    auto read = [&](quint32 count, Mesh &mesh) {
        mesh.clear();
        mesh.reserve(count);
        for (quint32 i = 0; i < count; ++i) {
            Vertex vertex{};
            for (float &value : vertex.position)
                input >> value;
            for (float &value : vertex.normal)
                input >> value;
            for (float &value : vertex.color)
                input >> value;
            if(surfaceData)for(float &value:vertex.surface)input >> value;
            mesh.push_back(vertex);
        }
    };
    read(sceneCount, scene);
    read(doorCount, door);
    if (input.status() != QDataStream::Ok || !file.atEnd()) {
        scene.clear();
        door.clear();
        return fail(QStringLiteral("场景网格读取失败"));
    }
    return true;
}
QMatrix4x4 segment(QVector3D a, QVector3D b, float radius) {
    QMatrix4x4 m;
    m.translate(a);
    m.rotate(QQuaternion::rotationTo({0, 1, 0}, (b - a).normalized()));
    m.scale(radius, (b - a).length(), radius);
    return m;
}
void append(Mesh &out, const Mesh &in, const QMatrix4x4 &matrix, QVector3D tint) {
    const auto normals = matrix.inverted().transposed();
    out.reserve(out.size() + in.size());
    for (const auto &v : in) {
        const auto p = matrix.map(QVector3D(v.position[0], v.position[1], v.position[2]));
        const auto n = normals.mapVector(QVector3D(v.normal[0], v.normal[1], v.normal[2])).normalized();
        auto result = vertex(p, n);
        result.color[0] = v.color[0] * tint.x();
        result.color[1] = v.color[1] * tint.y();
        result.color[2] = v.color[2] * tint.z();
        std::copy(std::begin(v.uv), std::end(v.uv), result.uv);
        std::copy(std::begin(v.surface), std::end(v.surface), result.surface);
        out.push_back(result);
    }
}
Mesh cube() {
    Mesh m;
    for (QVector3D n :
         std::vector<QVector3D>{{1, 0, 0}, {-1, 0, 0}, {0, 1, 0}, {0, -1, 0}, {0, 0, 1}, {0, 0, -1}}) {
        const auto up = std::abs(n.y()) > .9f ? QVector3D{0, 0, 1} : QVector3D{0, 1, 0};
        const auto u = QVector3D::crossProduct(up, n), v = QVector3D::crossProduct(n, u), center = n * .5f;
        const auto a = center - u * .5f - v * .5f, b = center + u * .5f - v * .5f,
                   c = center + u * .5f + v * .5f, d = center - u * .5f + v * .5f;
        tri(m, a, b, c, n, n, n);
        tri(m, a, c, d, n, n, n);
    }
    return m;
}
Mesh cylinder() {
    Mesh m;
    constexpr int sides = 12;
    for (int i = 0; i < sides; ++i) {
        const float a = float(i * 2 * Pi / sides), b = float((i + 1) * 2 * Pi / sides);
        const QVector3D na{std::cos(a), 0, std::sin(a)}, nb{std::cos(b), 0, std::sin(b)}, up{0, 1, 0};
        tri(m, na, na + up, nb + up, na, na, nb);
        tri(m, na, nb + up, nb, na, nb, nb);
        tri(m, {0, 1, 0}, na + up, nb + up, up, up, up);
        tri(m, {0, 0, 0}, nb, na, -up, -up, -up);
    }
    return m;
}
Mesh sphere() {
    Mesh m;
    constexpr int rings = 7, sides = 12;
    auto point = [](int ring, int side) {
        const double p = ring * Pi / rings, a = side * 2 * Pi / sides;
        return QVector3D(float(std::sin(p) * std::cos(a)), float(std::cos(p)),
                         float(std::sin(p) * std::sin(a)));
    };
    for (int i = 0; i < rings; ++i)
        for (int j = 0; j < sides; ++j) {
            const auto a = point(i, j), b = point(i + 1, j), c = point(i + 1, j + 1), d = point(i, j + 1);
            tri(m, a, b, c, a, b, c);
            tri(m, a, c, d, a, c, d);
        }
    return m;
}
Mesh hemisphere() {
    Mesh m;
    constexpr int rings = 10, sides = 40;
    auto point = [](int ring, int side) {
        const double p = ring * Pi / (2 * rings), a = side * 2 * Pi / sides;
        return QVector3D(float(std::sin(p) * std::cos(a)), float(std::cos(p)),
                         float(std::sin(p) * std::sin(a)));
    };
    for (int i = 0; i < rings; ++i)
        for (int j = 0; j < sides; ++j) {
            const auto a = point(i, j), b = point(i + 1, j), c = point(i + 1, j + 1), d = point(i, j + 1);
            tri(m, a, b, c, a, b, c);
            tri(m, a, c, d, a, c, d);
        }
    return m;
}
Mesh throwable(SkillEffect effect) {
    Mesh m;
    if (effect == SkillEffect::Smoke) {
        rod(m, {0, -.10f, 0}, {0, .10f, 0}, .075f, {.70f, .77f, .81f});
        rod(m, {0, -.04f, 0}, {0, .035f, 0}, .078f, {.94f, .94f, .90f});
    } else {
        round(m, {0, -.01f, 0}, {.095f, .105f, .095f}, {.28f, .39f, .16f});
        for (float x : {-.05f, .05f})
            box(m, {x, -.01f, .075f}, {.015f, .14f, .025f}, {.12f, .18f, .09f});
    }
    box(m, {0, .10f, 0}, {.06f, .04f, .06f}, {.22f, .26f, .27f});
    rod(m, {.02f, .11f, 0}, {.08f, .02f, 0}, .012f, {.70f, .67f, .41f});
    return m;
}
Mesh weapon(WeaponKind kind, bool hands) {
    if (const auto &asset = builtinWeapon(kind); asset.ready()) {
        auto result = asset.mesh;
        if (hands)
            append(result, weaponHands(kind), QMatrix4x4{});
        return result;
    }
    Mesh m;
    const QVector3D metal{.24f, .31f, .37f}, dark{.055f, .075f, .09f};
    const QVector3D accent = kind == WeaponKind::Sniper   ? QVector3D{.43f, .59f, .86f}
                             : kind == WeaponKind::Smg    ? QVector3D{.96f, .46f, .17f}
                             : kind == WeaponKind::Pistol ? QVector3D{.86f, .68f, .30f}
                                                          : QVector3D{.29f, .72f, .55f};
    if (kind == WeaponKind::Pistol) {
        // Short squared slide, sloping grip, trigger guard and iron sights; no stock or optic.
        box(m, {0, .025f, -.22f}, {.16f, .16f, .48f}, {.47f, .49f, .50f});
        box(m, {0, -.065f, -.16f}, {.135f, .075f, .34f}, dark);
        auto grip = transform({0, -.23f, -.02f}, {.14f, .30f, .17f});
        grip.rotate(-12, 1, 0, 0);
        static const auto primitive = cube();
        append(m, primitive, grip, dark);
        rod(m, {0, .02f, -.45f}, {0, .02f, -.50f}, .036f, dark);
        box(m, {0, .13f, -.42f}, {.03f, .05f, .035f}, accent);
        for (float x : {-.055f, .055f})
            box(m, {x, .125f, -.025f}, {.025f, .045f, .045f}, dark);
        box(m, {0, -.18f, -.20f}, {.13f, .035f, .19f}, metal);
        box(m, {0, -.13f, -.30f}, {.13f, .10f, .035f}, metal);
        for (int i = 0; i < 5; ++i)
            box(m, {.082f, .035f, -.04f - i * .025f}, {.008f, .11f, .009f}, accent);
    } else if (kind == WeaponKind::Sniper) {
        // Long barrel, long tubular optic, bolt handle, compact magazine and folded bipod.
        box(m, {0, 0, -.24f}, {.15f, .17f, .65f}, metal);
        box(m, {0, -.02f, .20f}, {.14f, .16f, .30f}, dark);
        box(m, {0, .035f, .31f}, {.15f, .10f, .22f}, accent);
        rod(m, {0, .018f, -.55f}, {0, .018f, -1.48f}, .024f, metal);
        rod(m, {0, .018f, -1.40f}, {0, .018f, -1.51f}, .042f, dark);
        box(m, {0, -.16f, -.25f}, {.12f, .18f, .17f}, dark);
        rod(m, {.08f, .02f, -.09f}, {.19f, -.06f, -.04f}, .023f, accent);
        round(m, {.19f, -.06f, -.04f}, {.038f, .038f, .038f}, dark);
        for (float side : {-1.f, 1.f})
            rod(m, {side * .08f, -.06f, -.62f}, {side * .09f, -.10f, -.99f}, .015f, dark);
    } else if (kind == WeaponKind::Smg) {
        // Compact receiver, short shroud, narrow extended magazine and wire stock.
        box(m, {0, 0, -.18f}, {.19f, .19f, .43f}, metal);
        box(m, {0, .015f, -.43f}, {.16f, .14f, .20f}, dark);
        rod(m, {0, .01f, -.51f}, {0, .01f, -.67f}, .037f, metal);
        box(m, {0, -.28f, -.27f}, {.10f, .40f, .12f}, dark);
        box(m, {0, -.47f, -.27f}, {.12f, .04f, .14f}, accent);
        for (float side : {-1.f, 1.f}) {
            rod(m, {side * .065f, -.02f, .02f}, {side * .065f, -.02f, .34f}, .017f, dark);
            box(m, {side * .10f, .02f, -.36f}, {.018f, .07f, .16f}, accent);
        }
        box(m, {0, -.04f, .35f}, {.17f, .20f, .05f}, dark);
        box(m, {0, .13f, -.45f}, {.045f, .075f, .04f}, accent);
        box(m, {0, .13f, -.04f}, {.09f, .06f, .06f}, dark);
    } else {
        // Broad handguard, large segmented magazine, fixed stock and a short 1.5x optic.
        box(m, {0, 0, -.22f}, {.18f, .19f, .55f}, metal);
        box(m, {0, .01f, -.61f}, {.17f, .15f, .36f}, dark);
        rod(m, {0, .018f, -.75f}, {0, .018f, -1.08f}, .031f, metal);
        rod(m, {0, .018f, -1.04f}, {0, .018f, -1.13f}, .044f, dark);
        box(m, {0, -.20f, -.29f}, {.15f, .28f, .20f}, metal);
        box(m, {0, -.39f, -.25f}, {.15f, .14f, .19f}, dark);
        box(m, {0, -.02f, .19f}, {.15f, .17f, .27f}, dark);
        box(m, {0, .035f, .25f}, {.16f, .10f, .22f}, accent);
        for (int i = 0; i < 5; ++i)
            box(m, {.095f, .025f, -.70f + i * .065f}, {.015f, .07f, .02f}, accent);
    }
    if (kind != WeaponKind::Pistol)
        box(m, {0, -.19f, -.02f}, {.11f, .26f, .14f}, dark);
    if (hands)
        append(m, weaponHands(kind), QMatrix4x4{});
    return m;
}
Mesh weaponHands(WeaponKind kind) {
    Mesh m;
    const QVector3D dark{.055f, .075f, .09f};
    if (const auto &asset = builtinWeapon(kind); asset.ready()) {
        // Public/no-character fallback also grips the ACTUAL imported mesh rather
        // than the old block gun. Fine character hands remain in the private skin.
        const auto right = asset.rightPalm + QVector3D(.035f, -.005f, .01f);
        const auto left =
            asset.support + (kind == WeaponKind::Pistol || kind == WeaponKind::Smg ? QVector3D(-.035f, 0, 0)
                                                                                   : QVector3D(0, -.035f, 0));
        const QVector3D sleeve{.18f, .25f, .27f}, cuff{.10f, .14f, .15f};
        // Both sleeve roots begin well below/outside the camera frame. Their
        // flat caps can therefore never appear as detached shoulder stumps.
        rod(m, {.62f, -1.42f, .32f}, right + QVector3D(.035f, -.10f, .07f), .065f, sleeve);
        rod(m, right + QVector3D(.035f, -.10f, .07f), right, .042f, cuff);
        round(m, right, {.05f, .075f, .055f}, dark);
        if (kind != WeaponKind::Pistol) {
            const auto wrist = left + (kind == WeaponKind::Smg ? QVector3D(-.07f, -.02f, .06f)
                                                               : QVector3D(-.02f, -.07f, .08f));
            rod(m, {-.70f, -1.42f, .22f}, wrist, .060f, sleeve);
            rod(m, wrist, left, .04f, cuff);
            round(m, left,
                  kind == WeaponKind::Smg ? QVector3D(.043f, .075f, .045f) : QVector3D(.05f, .045f, .065f),
                  dark);
        }
        for (int i = 0; i < 4; ++i) {
            const float z = -.040f + i * .026f;
            if (kind == WeaponKind::Smg) {
                const float y = -.045f + i * .028f;
                rod(m, left + QVector3D(0, y, -.027f), left + QVector3D(.038f, y, -.031f), .010f, cuff);
                rod(m, left + QVector3D(.038f, y, -.031f), left + QVector3D(.047f, y, .012f), .010f, cuff);
            } else if (kind != WeaponKind::Pistol) {
                rod(m, left + QVector3D(-.038f, 0, z), left + QVector3D(-.045f, .055f, z), .010f, cuff);
                rod(m, left + QVector3D(.038f, 0, z), left + QVector3D(.040f, .04f, z), .009f, cuff);
            }
        }
        return m;
    }
    const QVector3D accent = kind == WeaponKind::Sniper   ? QVector3D{.43f, .59f, .86f}
                             : kind == WeaponKind::Smg    ? QVector3D{.96f, .46f, .17f}
                             : kind == WeaponKind::Pistol ? QVector3D{.86f, .68f, .30f}
                                                          : QVector3D{.29f, .72f, .55f};
    const float support = kind == WeaponKind::Pistol ? -.08f : kind == WeaponKind::Sniper ? -.60f : -.46f;
    rod(m, {.15f, -.43f, .28f}, {.02f, -.17f, -.04f}, .082f, {.22f, .31f, .36f});
    rod(m, {-.28f, -.39f, .12f}, {-.06f, -.09f, support}, .075f, {.22f, .31f, .36f});
    round(m, {.02f, -.17f, -.04f}, {.085f, .10f, .09f}, dark);
    round(m, {-.06f, -.09f, support}, {.085f, .075f, .10f}, dark);
    box(m, {.10f, -.34f, .16f}, {.14f, .10f, .12f}, accent);
    return m;
}
Mesh weaponCharacterFill(WeaponKind kind) {
    Mesh m;
    const QVector3D sleeve{.12f, .18f, .22f};
    const QVector3D cuff{.08f, .12f, .14f};
    const QVector3D glove{.045f, .065f, .08f};

    // These short tapered entries stay at the lower frame edge and sit behind
    // the detailed private-character forearms.  No shoulder sphere is used:
    // round caps were visible as detached black blobs during real-frame review.
    rod(m, {.36f, -.54f, .36f}, {.24f, -.43f, .26f}, .069f, sleeve);
    rod(m, {-.42f, -.53f, .24f}, {-.30f, -.40f, .14f}, .066f, sleeve);

    if (kind != WeaponKind::Pistol)
        return m;
    const auto &asset = builtinWeapon(kind);
    if (!asset.ready())
        return m;

    // Pistol is authored as a one-handed world stance, but first-person ADS
    // needs both hands visible.  Add only the missing left chain at the actual
    // pistol support surface; the character's existing right hand is untouched.
    const auto palm = asset.support + QVector3D(-.018f, 0, 0);
    const auto wrist = palm + QVector3D(-.027f, -.050f, .045f);
    rod(m, {-.18f, -.34f, .10f}, wrist, .038f, sleeve);
    rod(m, wrist, palm, .027f, cuff);
    round(m, palm, {.034f, .040f, .046f}, glove);
    for (int finger = 0; finger < 4; ++finger) {
        const float z = -.039f + finger * .026f;
        rod(m, palm + QVector3D(-.025f, 0, z),
            palm + QVector3D(-.032f, .034f, z), .0065f, glove);
        rod(m, palm + QVector3D(.024f, 0, z),
            palm + QVector3D(.029f, .025f, z), .006f, glove);
    }
    return m;
}
Mesh meleeGlove() {
    Mesh m;
    const QVector3D glove{.09f, .12f, .13f};
    round(m, {-.032f, -.005f, .03f}, {.067f, .115f, .055f}, glove);
    for (int i = 0; i < 4; ++i) {
        const float y = -.065f + i * .038f;
        rod(m, {-.045f, y, -.004f}, {.018f, y, -.008f}, .013f, glove);
        rod(m, {.018f, y, -.008f}, {.028f, y, .030f}, .012f, glove);
    }
    rod(m, {-.047f, .075f, .045f}, {.01f, .083f, .045f}, .018f, glove);
    return m;
}
Mesh meleeHands() {
    auto m = meleeGlove();
    rod(m, {.18f, -.39f, .28f}, {.025f, -.19f, .13f}, .060f, {.18f, .25f, .27f});
    rod(m, {.025f, -.19f, .13f}, {-.04f, -.075f, .065f}, .042f, {.09f, .12f, .13f});
    return m;
}
Mesh meleeGuardHand() {
    Mesh m;
    const QVector3D glove{.09f, .12f, .13f};
    // An unarmed, partially open left guard: its wrist is the mesh origin.
    // Unlike creed_glove this contains no knife and follows the left hand IK.
    round(m, {0, 0, -.035f}, {.067f, .032f, .073f}, glove);
    for (int i = 0; i < 4; ++i) {
        const float x = -.026f + i * .017f;
        const float length = i == 0 || i == 3 ? .028f : .039f;
        const QVector3D base{x, .003f, -.064f};
        const QVector3D knuckle{x, .018f, -.064f - length};
        const QVector3D tip{x, -.005f, -.076f - length};
        rod(m, base, knuckle, .008f, glove);
        rod(m, knuckle, tip, .007f, glove);
    }
    rod(m, {.027f, -.003f, -.020f}, {.048f, -.002f, -.045f}, .010f, glove);
    rod(m, {.048f, -.002f, -.045f}, {.043f, .008f, -.069f}, .009f, glove);
    return m;
}
Mesh soldierMeleeUpper() {
    Mesh m;
    const QVector3D armor{.43f, .51f, .54f};
    box(m, {0, 1.13f, 0}, {.56f, .59f, .36f}, armor);
    round(m, {0, 1.66f, 0}, {.245f, .27f, .23f}, armor);
    box(m, {0, 1.66f, -.217f}, {.34f, .115f, .06f}, {.14f, .73f, .81f});
    // Both arms are drawn separately from their own shoulder-elbow-wrist chains.
    return m;
}
QVector3D weaponSight(WeaponKind kind) {
    const auto &asset = builtinWeapon(kind);
    if (asset.ready())
        return asset.sight;
    return {0, .13f, -.02f};
}
QVector3D weaponMuzzle(WeaponKind kind) {
    const auto &asset = builtinWeapon(kind);
    if (asset.ready())
        return asset.muzzle;
    switch (kind) {
    case WeaponKind::Sniper:
        return {0, .018f, -1.51f};
    case WeaponKind::Smg:
        return {0, .01f, -.67f};
    case WeaponKind::Pistol:
        return {0, .02f, -.50f};
    default:
        return {0, .018f, -1.13f};
    }
}
Mesh soldierLower() {
    Mesh m;
    const QVector3D armor{.43f, .51f, .54f}, fabric{.19f, .25f, .28f}, dark{.065f, .085f, .10f};
    for (float side : {-1.f, 1.f}) {
        rod(m, {side * .16f, .16f, 0}, {side * .16f, .82f, 0}, .115f, fabric);
        box(m, {side * .16f, .10f, -.07f}, {.24f, .20f, .37f}, dark);
        box(m, {side * .16f, .48f, -.10f}, {.23f, .23f, .10f}, armor);
    }
    box(m, {0, .82f, 0}, {.49f, .24f, .32f}, dark);
    return m;
}
Mesh soldierLow() {
    Mesh m;
    const QVector3D armor{.43f, .51f, .54f};
    const QVector3D fabric{.19f, .25f, .28f};
    const QVector3D dark{.065f, .085f, .10f};
    box(m, {0, 1.13f, 0}, {.56f, .59f, .36f}, armor);
    box(m, {0, 1.62f, 0}, {.34f, .34f, .30f}, armor);
    box(m, {0, 1.64f, -.17f}, {.30f, .10f, .05f}, {.14f, .73f, .81f});
    box(m, {0, .80f, 0}, {.48f, .22f, .31f}, dark);
    for (float side : {-1.f, 1.f}) {
        box(m, {side * .16f, .38f, 0}, {.20f, .65f, .22f}, fabric);
        box(m, {side * .36f, 1.16f, -.12f}, {.16f, .50f, .18f}, fabric);
    }
    box(m, {.10f, 1.20f, -.48f}, {.14f, .15f, .82f}, dark);
    return m;
}
Mesh heldThrowable(SkillEffect effect, bool primed) {
    auto m = throwable(effect);
    const QVector3D glove{.085f, .115f, .12f}, seam{.24f, .30f, .29f}, sleeve{.18f, .29f, .28f};
    // Connected palm -> wrist -> cuff -> forearm, not a sphere beside the aim.
    box(m, {.035f, -.06f, .095f}, {.105f, .12f, .045f}, glove);
    rod(m, {.055f, -.11f, .10f}, {.075f, -.18f, .14f}, .038f, glove);
    rod(m, {.075f, -.17f, .14f}, {.19f, -.42f, .32f}, .058f, sleeve);
    rod(m, {.07f, -.16f, .13f}, {.085f, -.20f, .16f}, .061f, seam);
    for (int i = 0; i < 4; ++i) {
        const float y = -.09f + i * .031f;
        rod(m, {.065f, y, .085f}, {-.015f, y, .092f}, .014f, glove);
        rod(m, {-.015f, y, .092f}, {-.055f, y, .045f}, .013f, glove);
        box(m, {.035f, y, .112f}, {.032f, .012f, .008f}, seam);
    }
    rod(m, {.077f, -.02f, .08f}, {.10f, .035f, .045f}, .018f, glove);
    rod(m, {.10f, .035f, .045f}, {.065f, .065f, .005f}, .016f, glove);
    // The pin hand moves down/outward once armed. It stays visibly attached to
    // its sleeve and no longer floats as a gray ball in front of the reticle.
    const QVector3D palm = primed ? QVector3D{-.25f, -.10f, .10f} : QVector3D{-.12f, .055f, .06f};
    box(m, palm, {.075f, .075f, .035f}, glove);
    const auto wrist = palm + QVector3D{-.015f, -.065f, .025f};
    rod(m, palm, wrist, .027f, glove);
    rod(m, wrist, {-.34f, -.43f, .34f}, .046f, sleeve);
    rod(m, wrist, wrist + QVector3D{-.015f, -.035f, .025f}, .048f, seam);
    for (int i = 0; i < 4; ++i) {
        const auto finger = palm + QVector3D{-.025f + i * .016f, .035f, -.005f};
        rod(m, finger, finger + QVector3D{.014f, .03f, -.025f}, .009f, glove);
    }
    rod(m, palm + QVector3D{.03f, 0, 0}, palm + QVector3D{.048f, .025f, -.025f}, .011f, glove);
    if (primed)
        rod(m, palm + QVector3D{0, .055f, -.02f}, palm + QVector3D{.045f, .055f, -.02f}, .008f,
            {.9f, .75f, .3f});
    return m;
}
Mesh soldierUpper(WeaponKind kind, std::optional<SkillEffect> held, const Mesh *gunOverride) {
    Mesh m;
    const QVector3D armor{.43f, .51f, .54f}, fabric{.19f, .25f, .28f}, dark{.065f, .085f, .10f};
    box(m, {0, 1.13f, 0}, {.56f, .59f, .36f}, armor);
    box(m, {0, 1.18f, -.20f}, {.40f, .30f, .065f}, {.76f, .48f, .21f});
    for (float side : {-1.f, 1.f}) {
        round(m, {side * .34f, 1.32f, 0}, {.16f, .17f, .17f}, armor);
        if (!held && kind == WeaponKind::Pistol && side < 0) {
            rod(m, {-.34f, 1.28f, 0}, {-.37f, 1.02f, -.015f}, .10f, fabric);
            rod(m, {-.37f, 1.02f, -.015f}, {-.29f, .85f, -.08f}, .09f, fabric);
            continue;
        }
        rod(m, {side * .34f, 1.28f, 0}, {side * .34f, 1.08f, -.18f}, .10f, fabric);
        rod(m, {side * .34f, 1.08f, -.18f}, {.10f + side * .1f, 1.22f, -.57f}, .09f, fabric);
    }
    round(m, {0, 1.66f, 0}, {.245f, .27f, .23f}, armor);
    box(m, {0, 1.66f, -.217f}, {.34f, .115f, .06f}, {.14f, .73f, .81f});
    box(m, {0, 1.45f, -.10f}, {.25f, .10f, .22f}, dark);
    if (held)
        append(m, throwable(*held), transform({.12f, 1.27f, -.50f}));
    else
        append(m, gunOverride ? *gunOverride : weapon(kind, false),
               transform({.12f, 1.24f, -.45f}, {.8f, .8f, .8f}));
    return m;
}
Mesh soldier(WeaponKind kind, const Mesh *gunOverride) {
    auto m = soldierLower();
    append(m, soldierUpper(kind, {}, gunOverride), QMatrix4x4{});
    return m;
}
QMatrix4x4 upperBodyPose(double lean) {
    lean = std::isfinite(lean) ? std::clamp(lean, -1., 1.) : 0;
    const double angle = lean * LeanAngle * Pi / 180;
    const double height = EyeHeight - LeanPivot;
    QMatrix4x4 pose;
    // Keep the model's eye aligned with the authoritative, head-swept eye.
    // Legs stay planted; this is a lightweight upper-body rigid pose, not a rig.
    pose.translate(float(LeanDistance * lean - height * std::sin(angle)),
                   float(height * (1 - std::cos(angle))), 0);
    pose.translate(0, float(LeanPivot), 0);
    pose.rotate(float(-lean * LeanAngle), 0, 0, 1);
    pose.translate(0, float(-LeanPivot), 0);
    return pose;
}
Mesh ground(const Map &map) {
    Mesh m;
    // Five disjoint floor tiles. Never put two differently coloured surfaces at Y=0.
    const float width = float(map.width), depth = float(map.depth), margin = float(ThrowableMargin);
    const bool industrial = map.interactiveDoorWall >= 0;
    box(m, {0, -.10f, 0}, {float(map.width), .20f, float(map.depth)},
        industrial ? QVector3D{.12f, .15f, .16f} : QVector3D{.36f, .40f, .39f});
    for (float sign : {-1.f, 1.f}) {
        box(m, {0, -.10f, sign * (depth + margin) / 2}, {width + 2 * margin, .20f, margin},
            {.20f, .25f, .23f});
        box(m, {sign * (width + margin) / 2, -.10f, 0}, {margin, .20f, depth}, {.20f, .25f, .23f});
    }
    return m;
}
Mesh scenery(const Map &map) {
    Mesh m = ground(map);
    for (std::size_t i = 0; i < map.walls.size(); ++i) {
        if (int(i) == map.interactiveDoorWall)
            continue; // Drawn dynamically so F interaction changes immediately.
        const auto &b = map.walls[i];
        const QVector3D c{float(b.center.x), float(b.center.y), float(b.center.z)},
            size{float(b.size.x), float(b.size.y), float(b.size.z)};
        box(m, c, size, i < 4 ? QVector3D{.19f, .27f, .32f} : QVector3D{.27f, .35f, .38f});
        box(m, c + QVector3D{0, size.y() / 2 + .035f, 0}, {size.x() + .05f, .07f, size.z() + .05f},
            {.53f, .64f, .65f});
        if (size.x() > size.z()) {
            for (float side : {-1.f, 1.f}) {
                box(m, c + QVector3D{0, size.y() * .25f, side * (size.z() / 2 + .015f)},
                    {size.x(), .09f, .025f}, {.92f, .57f, .19f});
                for (float x = -size.x() / 2 + .8f; x < size.x() / 2; x += 2.5f)
                    box(m, c + QVector3D{x, 0, side * (size.z() / 2 + .03f)}, {.05f, size.y() * .75f, .04f},
                        {.38f, .48f, .51f});
            }
        } else
            for (float side : {-1.f, 1.f})
                box(m, c + QVector3D{side * (size.x() / 2 + .015f), size.y() * .25f, 0},
                    {.025f, .09f, size.z()}, {.20f, .70f, .76f});
    }
    // Decorative lanes and platforms share the single cached static mesh.
    for (int z = -int(map.depth / 2) + 5; z < map.depth / 2 - 5; z += 3)
        box(m, {0, .011f, float(z)}, {.10f, .008f, .8f}, {.86f, .68f, .25f});
    const auto disk = cylinder();
    for (const auto &p : map.targets) {
        append(m, disk, transform({float(p.x), .008f, float(p.z)}, {.85f, .025f, .85f}), {.64f, .41f, .16f});
        box(m, {float(p.x), .015f, float(p.z) + 1.1f}, {1.4f, .01f, .12f}, {.97f, .64f, .20f});
    }
    for (const auto &p : map.spawns)
        box(m, {float(p.x), .014f, float(p.z)}, {1.4f, .012f, 1.4f}, {.19f, .48f, .50f});
    for (double x : {-map.width / 2 + 3, map.width / 2 - 3})
        for (double z : {-map.depth / 2 + 3, 0., map.depth / 2 - 3}) {
            box(m, {float(x), 2.3f, float(z)}, {.16f, 4.6f, .16f}, {.17f, .23f, .26f});
            box(m, {float(x), 4.2f, float(z)}, {.8f, .10f, .30f}, {.69f, .89f, .91f});
        }
    if (map.interactiveDoorWall >= 0) {
        // Approved industrial-outpost treatment, folded into the cached static
        // mesh so llvmpipe pays one scene draw call instead of loading a 25k
        // triangle Blender scene every frame.
        box(m, {0, .015f, 0}, {28.f, .03f, 24.f}, {.18f, .22f, .23f});
        for (float x : {-12.5f, 12.5f})
            box(m, {x, .036f, 0}, {.10f, .018f, 35.f}, {.02f, .54f, .67f});
        for (float z : {-12.f, 12.f})
            box(m, {0, .037f, z}, {18.f, .02f, .09f}, {.94f, .31f, .05f});

        // Warm windows, lintel sign and roof equipment make the central shell
        // read as a real occupied warehouse from both approach lanes.
        for (float x : {-6.8f, -3.8f, 3.8f, 6.8f})
            box(m, {x, 2.45f, 6.19f}, {1.65f, .82f, .045f}, {.78f, .50f, .18f});
        box(m, {0, 3.62f, 6.20f}, {5.2f, .48f, .055f}, {.84f, .27f, .055f});
        for (float x : {-6.f, 0.f, 6.f}) {
            box(m, {x, 4.72f, -1.f}, {1.1f, .45f, 1.3f}, {.10f, .15f, .17f});
            box(m, {x, 5.10f, -1.f}, {.62f, .34f, .70f}, {.30f, .38f, .39f});
        }

        // Low-cost prop clusters and light masts: all are merged into this
        // mesh and therefore do not add draw calls.
        for (const QVector3D p : {QVector3D{-18.f, .65f, -14.f}, QVector3D{18.f, .65f, 14.f},
                                  QVector3D{-15.f, .65f, 11.f}, QVector3D{15.f, .65f, -12.f}}) {
            box(m, p, {1.4f, 1.3f, 1.4f}, {.28f, .34f, .34f});
            box(m, p + QVector3D{0, .67f, 0}, {1.46f, .05f, 1.46f}, {.95f, .31f, .05f});
        }
        for (const QVector3D p : {QVector3D{-20.f, 2.4f, -15.f}, QVector3D{-20.f, 2.4f, 15.f},
                                  QVector3D{20.f, 2.4f, -15.f}, QVector3D{20.f, 2.4f, 15.f}}) {
            box(m, p, {.16f, 4.8f, .16f}, {.08f, .12f, .14f});
            box(m, p + QVector3D{0, 2.0f, 0}, {.85f, .12f, .34f}, {.82f, .68f, .31f});
        }
    }
    return m;
}
} // namespace fps::visual
