#include "builtinweapons.h"
#include <QCryptographicHash>
#include <QDebug>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QResource>
#include <QtEndian>
#include <array>
#include <cmath>
#include <cstring>
#include <stdexcept>

// Force the Qt resource object out of the static graphics library in every
// consumer (including tests), not only the main executable.
static void initializeBuiltinWeaponResources() {
    Q_INIT_RESOURCE(bundled_weapons);
}

namespace fps::visual {
namespace {
void require(bool condition, const char *message) {
    if (!condition)
        throw std::runtime_error(message);
}
QVector3D socket(QJsonValue value) {
    const auto a = value.toArray();
    require(a.size() == 3, "Missing bundled weapon socket");
    QVector3D result;
    for (int i = 0; i < 3; ++i) {
        const double n = a[i].toDouble(100);
        require(std::isfinite(n) && std::abs(n) < 4, "Invalid bundled weapon socket");
        result[i] = float(n);
    }
    return result;
}
BuiltinWeapon load(const char *key) {
    BuiltinWeapon result;
    try {
        QFile manifest(":/data/weapons/manifest.json");
        require(manifest.open(QIODevice::ReadOnly) && manifest.size() < 65536,
                "Missing bundled weapon manifest");
        QJsonParseError parse;
        const auto document = QJsonDocument::fromJson(manifest.readAll(), &parse);
        require(parse.error == QJsonParseError::NoError && document.object()["format"] == 2 &&
                    document.object()["profile"] == "BOUNDARY_PUBLIC_WEAPONS_V2",
                "Invalid bundled weapon manifest");
        const auto meta = document.object()["weapons"].toObject()[key].toObject();
        result.name = meta["name"].toString();
        require(!result.name.isEmpty() && result.name.size() <= 100, "Missing bundled weapon name");
        result.muzzle = socket(meta["muzzle"]);
        result.sight = socket(meta["sight"]);
        result.support = socket(meta["support"]);
        result.rightPalm = socket(meta["rightPalm"]);
        require(result.muzzle.z() < -.25f, "Bundled muzzle must face -Z");
        QFile mesh(QString(":/data/weapons/%1.bfw").arg(key));
        constexpr qsizetype stride = 14 * 4, maxVertices = 500000;
        require(mesh.open(QIODevice::ReadOnly) && mesh.size() >= 12 &&
                    mesh.size() <= 12 + maxVertices * stride,
                "Bundled weapon size limit");
        const auto data = mesh.readAll();
        const auto *bytes = reinterpret_cast<const uchar *>(data.constData());
        require(data.left(4) == "BFWM" && qFromLittleEndian<quint32>(bytes + 4) == 2,
                "Invalid bundled weapon header");
        const quint32 count = qFromLittleEndian<quint32>(bytes + 8);
        require(count >= 3 && count <= maxVertices && count % 3 == 0 && data.size() == 12 + count * stride,
                "Invalid bundled weapon vertices");
        require(QString::fromLatin1(QCryptographicHash::hash(data, QCryptographicHash::Sha256).toHex()) ==
                    meta["meshSha256"].toString(),
                "Bundled weapon checksum mismatch");
        result.mesh.reserve(count);
        for (quint32 i = 0; i < count; ++i) {
            float values[14];
            for (int j = 0; j < 14; ++j) {
                const auto bits = qFromLittleEndian<quint32>(bytes + 12 + i * stride + j * 4);
                std::memcpy(&values[j], &bits, 4);
                require(std::isfinite(values[j]), "Nonfinite bundled weapon vertex");
                require(j < 3 ? std::abs(values[j]) < 4 : true, "Bundled weapon bounds");
                if (j >= 6)
                    require(values[j] >= 0 && values[j] <= 1, "Bundled material/UV bounds");
            }
            const float normalLength = QVector3D(values[3], values[4], values[5]).length();
            require(normalLength > .98f && normalLength < 1.02f, "Invalid bundled weapon normal");
            require(values[13] == 1.f, "Bundled weapon must use its audited atlas");
            result.mesh.push_back({{values[0], values[1], values[2]},
                                   {values[3], values[4], values[5]},
                                   {values[6], values[7], values[8]},
                                   {values[9], values[10]},
                                   {values[11], values[12], values[13]}});
        }
    } catch (const std::exception &e) {
        result = {};
        result.error = QString::fromUtf8(e.what());
        qWarning() << "Bundled weapon" << key << result.error;
    }
    return result;
}
} // namespace
const BuiltinWeapon &builtinWeapon(WeaponKind kind) {
    static const bool resourcesReady = (initializeBuiltinWeaponResources(), true);
    (void)resourcesReady;
    static const std::array<BuiltinWeapon, 4> weapons{load("sniper"), load("smg"), BuiltinWeapon{},
                                                      load("pistol")};
    const int index = int(kind);
    static const BuiltinWeapon empty;
    return index >= 0 && index < int(weapons.size()) ? weapons[std::size_t(index)] : empty;
}
} // namespace fps::visual
