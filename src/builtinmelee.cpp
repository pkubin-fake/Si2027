#include "builtinmelee.h"
#include <QCryptographicHash>
#include <QDebug>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QResource>
#include <QtEndian>
#include <cmath>
#include <cstring>
#include <limits>
#include <stdexcept>

static void initializeBuiltinMeleeResources() {
    Q_INIT_RESOURCE(bundled_melee);
}

namespace fps::visual {
namespace {
constexpr qsizetype stride = 56;
constexpr quint32 maxVertices = 300000;
void require(bool condition, const char *message) {
    if (!condition)
        throw std::runtime_error(message);
}
QVector3D anchor(QJsonValue value) {
    require(value.isArray() && value.toArray().size() == 3, "Missing melee anchor");
    QVector3D v;
    const auto a = value.toArray();
    for (int i = 0; i < 3; ++i) {
        const auto n = a[i].toDouble(std::numeric_limits<double>::quiet_NaN());
        require(std::isfinite(n) && std::abs(n) < 2, "Invalid melee anchor");
        v[i] = float(n);
    }
    return v;
}
} // namespace

BuiltinMelee decodeBuiltinMelee(const QByteArray &manifest, const QByteArray &data) {
    BuiltinMelee result;
    try {
        require(!manifest.isEmpty() && manifest.size() <= 32768, "Melee manifest size limit");
        QJsonParseError parse;
        const auto document = QJsonDocument::fromJson(manifest, &parse);
        require(parse.error == QJsonParseError::NoError && document.isObject(), "Invalid melee JSON");
        const auto meta = document.object();
        require(meta["format"] == 1 && meta["profile"] == "BOUNDARY_MELEE_VISUAL_V1" &&
                    meta["key"] == "creed" && meta["mesh"] == "creed.bfw",
                "Unsupported melee profile or resource");
        require(meta["visualOnly"].toBool() && meta["notOfficial"].toBool() &&
                    meta["notOriginalGameAsset"].toBool(),
                "Missing melee provenance declaration");
        result.name = meta["name"].toString().trimmed();
        require(!result.name.isEmpty() && result.name.size() <= 100, "Invalid melee name");
        require(!meta["author"].toString().isEmpty() && !meta["license"].toString().isEmpty(),
                "Missing melee authorship/license");
        result.rightPalm = anchor(meta["rightPalm"]);
        result.palmNormal = anchor(meta["palmNormal"]);
        result.handDirection = anchor(meta["handDirection"]);
        result.bladeTip = anchor(meta["bladeTip"]);
        result.knucklePoint = anchor(meta["knucklePoint"]);
        result.knuckleAxis = anchor(meta["knuckleAxis"]);
        require(result.rightPalm.length() < .001f, "Melee origin must be its palm contact");
        for (const auto &v : {result.palmNormal, result.handDirection, result.knuckleAxis})
            require(v.length() > .99f && v.length() < 1.01f, "Invalid melee direction");
        require(std::abs(QVector3D::dotProduct(result.palmNormal, result.handDirection)) < .01f &&
                    std::abs(QVector3D::dotProduct(result.knuckleAxis, result.handDirection)) < .01f,
                "Melee hand/punch axes are not orthogonal");
        require(result.bladeTip.y() < -.3f && result.knucklePoint.z() < -.05f,
                "Melee reverse-grip silhouette mismatch");
        require(data.size() >= 12 && data.size() <= 12 + qsizetype(maxVertices) * stride,
                "Melee geometry size limit");
        const auto *bytes = reinterpret_cast<const uchar *>(data.constData());
        require(data.left(4) == "BFWM" && qFromLittleEndian<quint32>(bytes + 4) == 2,
                "Invalid melee geometry header");
        const auto count = qFromLittleEndian<quint32>(bytes + 8);
        require(count >= 3 && count <= maxVertices && count % 3 == 0 &&
                    data.size() == 12 + qsizetype(count) * stride,
                "Invalid melee vertex count");
        require(meta["vertexCount"].toDouble(-1) == count && meta["triangles"].toDouble(-1) == count / 3,
                "Melee manifest count mismatch");
        const auto hash =
            QString::fromLatin1(QCryptographicHash::hash(data, QCryptographicHash::Sha256).toHex());
        require(meta["meshSha256"].toString() == hash, "Melee geometry SHA256 mismatch");
        result.mesh.reserve(count);
        for (quint32 i = 0; i < count; ++i) {
            float values[14];
            for (int j = 0; j < 14; ++j) {
                const auto bits = qFromLittleEndian<quint32>(bytes + 12 + i * stride + j * 4);
                std::memcpy(&values[j], &bits, 4);
                require(std::isfinite(values[j]), "Nonfinite melee vertex");
                if (j < 3)
                    require(std::abs(values[j]) < 2, "Melee vertex bounds");
                if (j >= 6)
                    require(values[j] >= 0 && values[j] <= 1, "Melee material/UV bounds");
            }
            const float n = QVector3D(values[3], values[4], values[5]).length();
            require(n > .98f && n < 1.02f, "Invalid melee normal");
            require(values[13] == .25f,
                    "Melee reference mesh must use vertex-color PBR, not a gun texture atlas");
            result.mesh.push_back({{values[0], values[1], values[2]},
                                   {values[3], values[4], values[5]},
                                   {values[6], values[7], values[8]},
                                   {values[9], values[10]},
                                   {values[11], values[12], values[13]}});
        }
    } catch (const std::exception &e) {
        result = {};
        result.error = QString::fromUtf8(e.what());
    }
    return result;
}

const BuiltinMelee &builtinMelee() {
    static const BuiltinMelee asset = [] {
        initializeBuiltinMeleeResources();
        QFile manifest(":/data/melee/manifest.json"), mesh(":/data/melee/creed.bfw");
        if (!manifest.open(QIODevice::ReadOnly) || manifest.size() > 32768 ||
            !mesh.open(QIODevice::ReadOnly) || mesh.size() > 12 + qsizetype(maxVertices) * stride) {
            BuiltinMelee missing;
            missing.error = "Missing or oversized compiled melee resource";
            qWarning() << missing.error;
            return missing;
        }
        auto result = decodeBuiltinMelee(manifest.readAll(), mesh.readAll());
        if (!result.ready())
            qWarning() << "Builtin melee" << result.error;
        return result;
    }();
    return asset;
}
} // namespace fps::visual
