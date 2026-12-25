#include "weaponasset.h"
#include "appsettings.h"
#include <QCoreApplication>
#include <QCryptographicHash>
#include <QDir>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QSettings>
#include <QtEndian>
#include <algorithm>
#include <cmath>
#include <cstring>
#include <limits>
#include <stdexcept>

namespace fps::visual {
namespace {
void require(bool ok, const char *why) {
    if (!ok)
        throw std::runtime_error(why);
}
int integer(QJsonValue value, int low, int high) {
    const double n = value.toDouble(std::numeric_limits<double>::quiet_NaN());
    require(std::isfinite(n) && n == std::floor(n) && n >= low && n <= high, "Invalid weapon integer");
    return int(n);
}
QVector3D vector(QJsonValue value) {
    require(value.isArray() && value.toArray().size() == 3, "Invalid weapon socket");
    const auto a = value.toArray();
    QVector3D p;
    for (int i = 0; i < 3; ++i) {
        const auto n = a[i].toDouble(std::numeric_limits<double>::quiet_NaN());
        require(std::isfinite(n) && std::abs(n) <= 2, "Weapon socket out of bounds");
        p[i] = float(n);
    }
    return p;
}
float smooth(float t) {
    t = std::clamp(t, 0.f, 1.f);
    return t * t * (3 - 2 * t);
}
} // namespace
QString rifleDirectory() {
    const auto explicitPath = qEnvironmentVariable("FPS_RIFLE_DIR");
    if (!explicitPath.isEmpty())
        return explicitPath;
    const auto settings = appSettings();
    const auto selected = settings.value("weapon/rifleDirectory").toString();
    if (!selected.isEmpty())
        return selected;
    if (settings.value("weapon/basic", false).toBool())
        return {};
    QStringList candidates{QCoreApplication::applicationDirPath() + "/assets/weapons/honeybadger"};
#ifdef FPS_LOCAL_RIFLE_DIRECTORY
    candidates.push_back(QString::fromUtf8(FPS_LOCAL_RIFLE_DIRECTORY));
#endif
    for (const auto &candidate : candidates)
        if (QFile::exists(QDir(candidate).filePath("weapon.json")) &&
            QFile::exists(QDir(candidate).filePath("weapon.mesh")))
            return QDir(candidate).absolutePath();
    return {};
}
bool WeaponAsset::load(const QString &directory) {
    *this = WeaponAsset{};
    try {
        QFile manifest(QDir(directory).filePath("weapon.json"));
        require(manifest.open(QIODevice::ReadOnly) && manifest.size() <= 65536,
                "Weapon manifest missing or too large");
        QJsonParseError parse;
        const auto doc = QJsonDocument::fromJson(manifest.readAll(), &parse);
        require(parse.error == QJsonParseError::NoError && doc.isObject(), "Invalid weapon manifest");
        const auto meta = doc.object();
        require(integer(meta["format"], 1, 1) == 1 && meta["profile"] == "BOUNDARY_WEAPON_MESH_V1" &&
                    meta["kind"] == "rifle",
                "Unsupported weapon profile");
        name = meta["name"].toString().trimmed();
        require(!name.isEmpty() && name.size() <= 100, "Invalid weapon name");
        muzzle = vector(meta["muzzle"]);
        support = vector(meta["support"]);
        if (meta.contains("sight"))
            sight = vector(meta["sight"]);
        require(muzzle.z() < -.4f && muzzle.z() > -1.8f && std::abs(muzzle.x()) < .05f &&
                    std::abs(muzzle.y()) < .15f,
                "Invalid muzzle direction");
        require((support - QVector3D(0, -.065f, -.5f)).length() < .001f,
                "Weapon does not match the supported character palm socket");
        require(meta["addOptic"].isBool(), "Invalid optic flag");
        addOptic = meta["addOptic"].toBool();
        QFile geometry(QDir(directory).filePath("weapon.mesh"));
        constexpr int maxVertices = 300000;
        require(geometry.open(QIODevice::ReadOnly) && geometry.size() >= 12 &&
                    geometry.size() <= 12 + maxVertices * 36,
                "Weapon geometry size limit");
        const auto data = geometry.readAll();
        const auto *bytes = reinterpret_cast<const uchar *>(data.constData());
        require(data.left(4) == "BFWM" && qFromLittleEndian<quint32>(bytes + 4) == 1,
                "Invalid weapon geometry header");
        const auto count = qFromLittleEndian<quint32>(bytes + 8);
        require(count >= 3 && count <= maxVertices && count % 3 == 0 &&
                    data.size() == 12 + qsizetype(count) * 36,
                "Invalid weapon vertex count");
        const auto hash =
            QString::fromLatin1(QCryptographicHash::hash(data, QCryptographicHash::Sha256).toHex());
        require(meta["meshSha256"].toString() == hash, "Weapon geometry SHA256 mismatch");
        const auto list = meta["parts"].toArray();
        require(list.size() == 3, "Expected body, magazine and bolt parts");
        int next = 0;
        const QStringList expected{"body", "magazine", "bolt"};
        for (int i = 0; i < list.size(); ++i) {
            const auto obj = list[i].toObject();
            const int first = integer(obj["first"], 0, int(count));
            const int n = integer(obj["count"], 3, int(count));
            require(obj["name"] == expected[i] && first == next && n % 3 == 0 && n <= int(count) - first,
                    "Overlapping or invalid weapon part ranges");
            parts.push_back({expected[i], first, n});
            next += n;
        }
        require(next == int(count), "Incomplete weapon part coverage");
        mesh.reserve(count);
        for (quint32 i = 0; i < count; ++i) {
            float v[9];
            for (int j = 0; j < 9; ++j) {
                const quint32 bits = qFromLittleEndian<quint32>(bytes + 12 + i * 36 + j * 4);
                std::memcpy(&v[j], &bits, 4);
                require(std::isfinite(v[j]), "Nonfinite weapon vertex");
            }
            for (int j = 0; j < 3; ++j)
                require(std::abs(v[j]) < 2 && v[j + 6] >= 0 && v[j + 6] <= 1,
                        "Weapon position/color out of bounds");
            const auto n = QVector3D(v[3], v[4], v[5]).length();
            require(n > .98f && n < 1.02f, "Invalid weapon normal");
            mesh.push_back({{v[0], v[1], v[2]}, {v[3], v[4], v[5]}, {v[6], v[7], v[8]}});
        }
        return true;
    } catch (const std::exception &e) {
        *this = WeaponAsset{};
        error = QString::fromUtf8(e.what());
        return false;
    }
}
QMatrix4x4 weaponPartPose(const QString &part, float progress, float recoil) {
    QMatrix4x4 pose;
    if (!std::isfinite(progress) || !std::isfinite(recoil))
        return pose;
    progress = std::clamp(progress, 0.f, 1.f);
    if (part == "magazine") {
        const float out = smooth((progress - .16f) / .22f) * (1 - smooth((progress - .60f) / .24f));
        pose.translate(.08f * out, -.43f * out, .04f * out);
        pose.translate(0, -.15f, -.26f);
        pose.rotate(12 * out, 0, 0, 1);
        pose.translate(0, .15f, .26f);
    } else if (part == "bolt")
        pose.translate(0, 0, .075f * std::clamp(recoil, 0.f, 1.f));
    return pose;
}
} // namespace fps::visual
