#include "character.h"
#include "appsettings.h"
#include "meleepose.h"
#include "meleeviewmodel.h"
#include "mesh.h"
#include <QBuffer>
#include <QCoreApplication>
#include <QCryptographicHash>
#include <QDir>
#include <QFile>
#include <QImageReader>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QOpenGLContext>
#include <QSettings>
#include <QtEndian>
#include <algorithm>
#include <cmath>
#include <cstring>
#include <limits>
#include <stdexcept>

namespace fps::visual {
namespace {
void require(bool ok, const char *message) {
    if (!ok)
        throw std::runtime_error(message);
}
int integer(const QJsonValue &v, int low, int high) {
    const double n = v.toDouble(std::numeric_limits<double>::quiet_NaN());
    require(v.isDouble() && std::isfinite(n) && n == std::floor(n) && n >= low && n <= high,
            "Invalid character integer");
    return int(n);
}
float number(const QJsonValue &v, float low = -1000, float high = 1000) {
    const auto n = v.toDouble(std::numeric_limits<double>::quiet_NaN());
    require(std::isfinite(n) && n >= low && n <= high, "Invalid character scalar");
    return float(n);
}
quint32 word(const QByteArray &bytes, qsizetype offset) {
    require(offset >= 0 && offset <= bytes.size() - 4, "Truncated GLB word");
    return qFromLittleEndian<quint32>(reinterpret_cast<const uchar *>(bytes.constData() + offset));
}
QVector3D vector(const QJsonValue &value) {
    require(value.isArray() && value.toArray().size() == 3, "Invalid character vector");
    const auto a = value.toArray();
    return {number(a[0]), number(a[1]), number(a[2])};
}
QJsonValue optional(const QJsonObject &o, const char *key, const QJsonValue &fallback) {
    return o.contains(key) ? o[key] : fallback;
}

float smoothBand(float low, float high, float value) {
    const float t = std::clamp((value - low) / std::max(.0001f, high - low), 0.f, 1.f);
    return t * t * (3.f - 2.f * t);
}

// Left hand axes in the three authored viewmodel packs. Work in millimetres
// in the posed wrist frame so both the baked and shared skins use one fit.
namespace free_hand {
constexpr int count=8; // wrist, thumb, index, middle, ring, little, cuff, opposite hand
struct Fit {
    QVector3D point;
    float bend;
    int digit;
};
inline Fit sculpt(QVector3D p,bool dragon) {
    const float x=p.x(), y=p.y(), d=-p.z();
    const auto band=[](float a,float b,float v){return smoothBand(a,b,v);};
    const float hand=band(6,43,d);
    const float thumb=band(26,35,y+.065f*x)*(1-band(66,78,d));
    const float index=band(9,16,y);
    const float little=1-band(-29,-21,y);
    const float ring=(1-band(-12,-5,y))-little;
    const float middle=1-index-ring-little;
    const float root=62*index+66*middle+62*ring+52*little;
    const float along=band(root-7,root+25,d+.35f*std::max(0.f,x))*(1-thumb);
    const float tip=band(15,49,x);
    const float roll=band(7,38,x);
    const float natural=band(5,36,d+.32f*x);
    QVector3D out=p;
    out.setZ(-d*(1+.085f*hand)-along*(index*(6+10*tip)+middle*(4+5*tip)+ring*3+little*5));
    out.setX(x*(1-.107f*natural)-along*(index*1.f+middle*2.f+ring*6.f+little*9.f));
    out.setY(y*(1-.085f*natural)+thumb*natural*(3+4*roll)+along*(index*3.6f-ring*2.6f-little*5.f));
    // The high-volume pack has a wider terminal pad. Preserve the nail
    // surface and rotate it with the pad, blending across the joint.
    if(thumb>0.f){
        const float base=thumb*band(10,38,d+.18f*x);
        const float joint=band(14,33,x);
        const float end=band(25,47,x);
        const float radius=dragon?.76f+.19f*end:.97f;
        const float neck=1.f-.09f*std::exp(-std::pow((x-31.f)/5.f,2.f));
        const QVector3D hinge(23.f,42.f,-46.f);
        QVector3D v=p-hinge;
        v.setY(v.y()*neck*radius);
        v.setZ(v.z()*neck*radius);
        static const auto arc=QQuaternion::fromEulerAngles(0,34,13);
        static const auto broadArc=QQuaternion::fromEulerAngles(0,17,17);
        auto target=hinge+v*(1-joint)+(dragon?broadArc:arc).rotatedVector(v)*joint;
        if(dragon)target+=QVector3D(-3.f*end,-2.f*joint,2.f*end);
        target+=QVector3D(1.f+3.f*(1-end),-1.f-2.f*(1-end),-2.f-3.f*end);
        out=out*(1-base)+target*base;
    }
    // Gently vary the height of the metacarpals, fading before the cuff.
    const float back=band(12,37,d)*(1-band(58,80,d))*(1-band(-9,0,x));
    for(float line : {22.f,4.f,-15.f,-30.f}){
        float side=(y-line*(.51f+.008f*d))/5.4f;
        out.setX(out.x()-back*(.7f+.7f*band(35,60,d))*std::exp(-side*side));
    }
    if(thumb>.5f)return {out,band(22,39,y)*band(3,25,x)*thumb,1};
    return {out,along*band(root-3,root+18,d+roll*13),
            y>12?2:y>-8?3:y>-25?4:5};
}
inline bool fitMesh(CharacterAsset &asset,const CharacterPose &pose) {
    const bool shared=!pose.sourcePalette.empty();
    const int first=shared?int(pose.sourcePalette.size()):LocomotionJointCount;
    if(first+count>96 || !pose.rig.enabled)return false;
    const auto wrist=pose.rig.bind[20];
    if((wrist-QVector3D(-.24f,-.34f,-.6f)).length()>.001f)return false;
    const bool dragon=asset.name.startsWith(QStringLiteral("紫发龙翼"));
    const bool lace=shared && asset.name.startsWith(QStringLiteral("橙发")) &&
                    pose.primitives.size()==4;
    for(const auto &part:pose.primitives){
        const bool cuff=lace && (&part==&pose.primitives[0] || &part==&pose.primitives[1]);
        for(int i=part.first;i<part.first+part.count;++i){
            auto &v=asset.vertices[i];
            QVector3D pos(v.position[0],v.position[1],v.position[2]);
            QVector3D normal(v.normal[0],v.normal[1],v.normal[2]);
            bool left=true, right=true;
            for(int k=0;k<4;++k){
                const int driver=shared?pose.sourceDrivers[v.joints[k]]:v.joints[k];
                if(v.weights[k]>0 && driver!=20)left=false;
                if(v.weights[k]>0 && driver!=17)right=false;
            }
            if(!left && !right && !cuff)continue;
            if(shared){
                QMatrix4x4 skin;
                skin.fill(0);
                for(int k=0;k<4;++k)skin+=pose.sourcePalette[v.joints[k]]*v.weights[k];
                pos=skin.map(pos);
                normal=skin.inverted().transposed().mapVector(normal).normalized();
            }
            if(right){
                // Keep the other fingertips and cuff fixed. The distal pad
                // and nail share the same arc in wrist space.
                const auto q=(pos-pose.rig.bind[17])*1000;
                const float flex=smoothBand(14,36,-q.x())*smoothBand(23,35,q.y())*
                    smoothBand(10,26,-q.z())*(1-smoothBand(48,58,-q.z()));
                const float taper=dragon?smoothBand(4,35,-q.x())*smoothBand(21,34,q.y())*
                        smoothBand(6,21,-q.z())*(1-smoothBand(51,61,-q.z())):0.f;
                if(flex<=0 && taper<=0)continue;
                const QVector3D pivot(-31,43,-39);
                const auto turn=QQuaternion::fromEulerAngles(0,-9*flex,22*flex);
                auto local=q-pivot;
                if(dragon){
                    // The dragon pack has a single, fuller surface here.
                    local.setY(local.y()*(1-.24f*taper)-2*taper);
                    local.setZ(local.z()*(1-.34f*taper)+5*taper);
                }
                const auto point=pose.rig.bind[17]+(pivot+turn.rotatedVector(local))*.001f;
                const auto n=turn.rotatedVector(normal);
                for(int a=0;a<3;++a){
                    v.position[a]=point[a];
                    v.normal[a]=n[a];
                }
                v.joints[0]=first+7;
                v.weights[0]=1;
                v.weights[1]=v.weights[2]=v.weights[3]=0;
                continue;
            }
            const auto p=(pos-wrist)*1000;
            if(cuff){
                // The flared sleeve was offset towards the thumb and its
                // weights spanned several fingers. Rebind the opening as one
                // surface, preserving the original folds and UVs.
                const auto axis=(pose.rig.bind[19]-wrist).normalized();
                const float distance=QVector3D::dotProduct(p,axis);
                if(distance< -32 || distance>135 || p.lengthSquared()>165*165)continue;
                const float mix=1-smoothBand(42,135,distance);
                const float t=std::clamp(distance,0.f,62.f);
                const auto center=QVector3D(7-.23f*t,23-1.05f*t,19+.45f*t);
                const auto radial=p-center-axis*QVector3D::dotProduct(p-center,axis);
                const float r=radial.length();
                const float radius=std::clamp(29.f+.32f*(r-21),24.f,39.f);
                const float depth=distance<20.f ? .44f*distance-2.f : distance-13.2f;
                const auto opening=axis*depth+radial.normalized()*radius;
                const auto point=pos+(opening-p)*(.001f*mix);
                for(int a=0;a<3;++a){
                    v.position[a]=point[a];
                    v.normal[a]=normal[a];
                }
                v.joints[0]=first+6;
                v.weights[0]=1;
                v.weights[1]=v.weights[2]=v.weights[3]=0;
                continue;
            }
            if(p.z()>-7 || p.lengthSquared()>155*155)continue;
            const auto fit=sculpt(p,dragon);
            // Rotate normals with the local deformation, including nail surfaces.
            const auto dx=sculpt(p+QVector3D(.2f,0,0),dragon).point-fit.point;
            const auto dy=sculpt(p+QVector3D(0,.2f,0),dragon).point-fit.point;
            const auto dz=sculpt(p+QVector3D(0,0,.2f),dragon).point-fit.point;
            const auto n=(QVector3D::crossProduct(dy,dz)*normal.x()+
                          QVector3D::crossProduct(dz,dx)*normal.y()+
                          QVector3D::crossProduct(dx,dy)*normal.z()).normalized();
            for(int a=0;a<3;++a){
                v.position[a]=wrist[a]+fit.point[a]*.001f;
                v.normal[a]=n[a];
            }
            v.joints[0]=first;
            v.joints[1]=first+fit.digit;
            v.weights[0]=1-fit.bend;
            v.weights[1]=fit.bend;
            v.weights[2]=v.weights[3]=0;
        }
    }
    return true;
}
inline void animate(QOpenGLShaderProgram &program,const CharacterPose &pose,const QMatrix4x4 &hand,const QMatrix4x4 &forearm,const QMatrix4x4 &opposite,float pull) {
    const int first=pose.sourcePalette.empty()?LocomotionJointCount:int(pose.sourcePalette.size());
    const QVector3D anchors[]={{},{9,28,-33},{0,22,-66},{0,4,-71},{0,-15,-66},{0,-30,-56}};
    const float angles[]={0,-14,-12,-16,-20,-24};
    QMatrix4x4 tracks[count];
    tracks[0]=hand;
    tracks[6]=forearm;
    tracks[7]=opposite;
    for(int i=1;i<=5;++i){
        const QVector3D pivot=pose.rig.bind[20]+anchors[i]*.001f;
        const float flex=smoothBand(.03f*(i-1),.78f+.04f*i,pull);
        tracks[i]=hand;
        tracks[i].translate(pivot);
        tracks[i].rotate(angles[i]*flex,i==1?QVector3D(0,0,1):QVector3D(0,1,0));
        tracks[i].translate(-pivot);
    }
    program.setUniformValueArray(program.uniformLocation(QByteArray("joints[")+QByteArray::number(first)+"]"),tracks,count);
}
} // namespace free_hand
void widenArm(QVector3D &position, QVector3D &normal, QVector3D root, QVector3D wrist,
              float amount) {
    const auto bone = wrist - root;
    const float length = bone.length();
    if (length < .001f)
        return;
    const auto axis = bone / length;
    const float along = QVector3D::dotProduct(position - root, axis);
    if (along < -.025f || along > length + .025f)
        return;
    const auto centre = root + axis * std::clamp(along, 0.f, length);
    const auto radial = position - centre;
    const float radius = radial.length();
    if (radius > .115f)
        return; // Leave the wing armour and weapon-side ornaments untouched.
    const float endFade = smoothBand(-.02f, .07f, along) *
                          (1.f - smoothBand(length - .055f, length + .025f, along));
    const float scale = 1.f + amount * endFade;
    position = centre + radial * scale;
    const auto axialNormal = axis * QVector3D::dotProduct(normal, axis);
    normal = (axialNormal + (normal - axialNormal) / scale).normalized();
}

void reshapeKlareiRifleViewmodel(QVector3D &position, QVector3D &normal) {
    // The firearm viewmodel is a baked mesh, not the 21-joint melee skin. Give
    // both sleeves a human forearm cross-section without adding a second mesh.
    const QVector3D rightRoot{.35f, -.50f, -.16f}, rightWrist{.148f, -.32f, -.402f};
    const QVector3D leftRoot{-.15f, -.46f, -.23f}, leftWrist{.12564f, -.25007f, -.68301f};
    widenArm(position, normal, rightRoot, rightWrist, .24f);
    widenArm(position, normal, leftRoot, leftWrist, .18f);

    // Correct the baked right-hand pronation. Keep the wrist seam stationary,
    // then roll the palm/fingers outward around the actual forearm axis. A full
    // 180-degree inversion moved the fingers to the far side of the grip; this
    // bounded anatomical roll exposes the nails while retaining contact.
    const auto forearm = (rightWrist - rightRoot).normalized();
    const auto handForward = QVector3D(-.0116f, -.0006f, -.04125f).normalized();
    const auto offset = position - rightWrist;
    const float forward = QVector3D::dotProduct(offset, handForward);
    const auto handRadial = offset - handForward * forward;
    if (forward > -.018f && forward < .145f && handRadial.length() < .095f) {
        const float weight = smoothBand(-.012f, .025f, forward);
        constexpr float radians = -75.f * 3.14159265358979323846f / 180.f;
        const float c = std::cos(radians), s = std::sin(radians);
        const auto rotate = [&](QVector3D value) {
            return value * c + QVector3D::crossProduct(forearm, value) * s +
                   forearm * QVector3D::dotProduct(forearm, value) * (1.f - c);
        };
        const auto rolledOffset = rotate(offset);
        const auto rolledNormal = rotate(normal);
        position = rightWrist + offset * (1.f - weight) + rolledOffset * weight;
        normal = (normal * (1.f - weight) + rolledNormal * weight).normalized();
    }
}
} // namespace
QString characterPose(WeaponKind kind, const QString &held, bool primed) {
    if (held == "smoke")
        return "smoke";
    if (held == "frag")
        return primed ? "armed" : "frag";
    switch (kind) {
    case WeaponKind::Sniper:
        return "sniper";
    case WeaponKind::Smg:
        return "smg";
    case WeaponKind::Pistol:
        return "pistol";
    default:
        return "rifle";
    }
}
QString characterDirectory() {
    auto settings = appSettings();
    if (settings.value("character/basic", false).toBool())
        return {};
    const auto selected = settings.value("character/directory").toString();
    if (!selected.isEmpty())
        return selected;
    const QString custom = qEnvironmentVariable("FPS_CHARACTER_DIR");
    if (!custom.isEmpty())
        return custom;
    return {}; // No hard-coded skin: choose a folder in F1, or explicitly set the environment override.
}
bool CharacterAsset::load(const QString &directory) {
    *this = CharacterAsset{};
    try {
        QFile f(QDir(directory).filePath("character.glb"));
        require(f.open(QIODevice::ReadOnly), "Character GLB is absent or unreadable");
        require(f.size() >= 28 && f.size() <= 256 * 1024 * 1024, "Character GLB size limit");
        const auto bytes = f.readAll();
        assetId = QString::fromLatin1(QCryptographicHash::hash(bytes, QCryptographicHash::Sha256).toHex());
        require(word(bytes, 0) == 0x46546c67 && word(bytes, 4) == 2 &&
                    word(bytes, 8) == quint32(bytes.size()),
                "Invalid GLB 2 header");
        const auto jl = word(bytes, 12);
        require(jl % 4 == 0 && jl <= quint32(bytes.size() - 28) && word(bytes, 16) == 0x4e4f534a,
                "Invalid GLB JSON chunk");
        QJsonParseError parse;
        const auto json = QJsonDocument::fromJson(bytes.mid(20, jl), &parse);
        require(parse.error == QJsonParseError::NoError && json.isObject(), "Invalid GLB JSON");
        const auto root = json.object();
        QFile meta(QDir(directory).filePath("character.json"));
        require(meta.open(QIODevice::ReadOnly) && meta.size() < 1024 * 1024, "Character manifest missing");
        const auto manifest = QJsonDocument::fromJson(meta.readAll()).object();
        const int manifestVersion = integer(manifest["format"], 1, 4);
        if (manifest.contains("completeFirstPersonArms")) {
            require(manifest["completeFirstPersonArms"].isBool(),
                    "Invalid complete first-person arms policy");
            completeFirstPersonArms = manifest["completeFirstPersonArms"].toBool();
        }
        if (manifestVersion >= 2) {
            locomotion.coordinated = manifestVersion >= 3;
            locomotion.jointCount =
                locomotion.coordinated ? LocomotionJointCount : LegacyLocomotionJointCount;
            const auto profile = manifest["locomotion"].toObject();
            require(profile["profile"] ==
                        (locomotion.coordinated ? "BOUNDARY_LOCOMOTION_V2" : "BOUNDARY_LOCOMOTION_V1"),
                    "Unknown locomotion profile");
            const auto bind = profile["bind"].toArray(), soles = profile["soles"].toArray();
            require(bind.size() == locomotion.jointCount && soles.size() == 2, "Invalid locomotion rig");
            for (int i = 0; i < locomotion.jointCount; ++i) {
                locomotion.bind[i] = vector(bind[i]);
                require(locomotion.bind[i].length() < 2.5f, "Rig joint out of bounds");
            }
            require(locomotion.bind[0].lengthSquared() < .000001f && locomotion.bind[1].y() > .5f,
                    "Invalid locomotion root");
            for (int side = 0; side < 2; ++side) {
                require(soles[side].toArray().size() == 8, "Invalid sole samples");
                for (int i = 0; i < 8; ++i) {
                    locomotion.soles[side][i] = vector(soles[side].toArray()[i]);
                    require(locomotion.soles[side][i].length() < .6f, "Sole sample out of bounds");
                }
                const int hip = side == 0 ? 2 : 6;
                for (int j = hip; j < hip + 2; ++j) {
                    const float length = (locomotion.bind[j + 1] - locomotion.bind[j]).length();
                    require(length > .1f && length < .8f, "Invalid leg bone length");
                }
            }
            locomotion.stride = number(profile["stride"], 1.5f, 3.5f);
            locomotion.enabled = true;
        }
        const bool sharedRig = manifestVersion == 4;
        const auto sharedDefinition = manifest["sharedRig"].toObject();
        std::vector<int> sourceDrivers, sourceParents;
        std::vector<QVector3D> sourceBind;
        if (sharedRig) {
            require(sharedDefinition["profile"] == "BOUNDARY_SHARED_RIG_V1", "Unknown shared rig profile");
            const auto drivers = sharedDefinition["drivers"].toArray();
            const auto parents = sharedDefinition["parents"].toArray();
            const auto bind = sharedDefinition["bind"].toArray();
            require(drivers.size() >= 21 && drivers.size() <= 96 && parents.size() == drivers.size() &&
                        bind.size() == drivers.size(), "Invalid shared rig size");
            for (int i=0;i<drivers.size();++i) {
                sourceDrivers.push_back(integer(drivers[i],0,LocomotionJointCount-1));
                sourceParents.push_back(integer(parents[i],-1,i-1));
                const auto p=vector(bind[i]);require(p.length()<2.5f,"Shared rig bind out of bounds");
                sourceBind.push_back(p);
            }
        }
        auto viewmodelSkin = [&](const QString &key) {
            if (sharedRig) {
                if (!key.startsWith("fp_")) return false;
                require(manifest["poses"].toObject()[key].toObject()["skinProfile"] ==
                            "BOUNDARY_SHARED_VIEWMODEL_V1", "Missing shared viewmodel profile");
                return true;
            }
            const auto definition = manifest["poses"].toObject()[key].toObject();
            if (!definition.contains("skinProfile"))
                return false;
            require(manifestVersion == 3 && key == "fp_creed" &&
                        definition["skinProfile"] == "BOUNDARY_VIEWMODEL_V1",
                    "Unknown first-person skin profile");
            return true;
        };
        auto skinnedPose = [&](const QString &key) {
            return locomotion.enabled && (key.startsWith("world_") || viewmodelSkin(key));
        };
        auto rigForPose = [&](const QString &key) {
            auto rig = locomotion;
            const bool firstPerson = viewmodelSkin(key);
            if (!key.startsWith("world_") && !firstPerson) {
                rig.enabled = false;
                rig.coordinated = false;
                return rig;
            }
            if (!rig.coordinated)
                return rig;
            const auto definition = manifest["poses"].toObject()[key].toObject();
            QMatrix4x4 bodyPose;
            if (firstPerson) {
                const auto offset = vector(definition["viewmodelOffset"]);
                require(std::abs(offset.x()) <= .3f && std::abs(offset.z()) <= .3f && offset.y() >= -1.8f &&
                            offset.y() <= -1.3f && offset.length() <= 1.8f,
                        "First-person body origin out of bounds");
                bodyPose.translate(offset);
            }
            if (definition.contains("bodyYawDegrees")) {
                require(key == "world_pistol" || key == "world_creed",
                        "Body stance override is only supported by single-hand poses");
                const float yaw = number(definition["bodyYawDegrees"], -25, 25);
                bodyPose.translate(locomotion.bind[1]);
                bodyPose.rotate(yaw, 0, 1, 0);
                bodyPose.translate(-locomotion.bind[1]);
                QMatrix4x4 rotation;
                rotation.rotate(yaw, 0, 1, 0);
                for (auto &sole : rig.soles)
                    for (auto &offset : sole)
                        offset = rotation.mapVector(offset);
            }
            const auto bind = definition["bind"].toArray();
            require(bind.size() == LocomotionJointCount, "Missing per-pose inverse bind skeleton");
            for (int i = 0; i < LocomotionJointCount; ++i) {
                const auto point = vector(bind[i]);
                require(point.length() < 2.5f, "Pose joint out of bounds");
                if (i < 15)
                    require(
                        (point - (i == 0 ? locomotion.bind[i] : bodyPose.map(locomotion.bind[i]))).length() <
                            .0001f,
                        "Pose body bind mismatch");
                rig.bind[i] = point;
            }
            for (int base : {15, 18})
                for (int i = base; i < base + 2; ++i) {
                    const float length = (rig.bind[i + 1] - rig.bind[i]).length();
                    require(length > .07f && length < .7f, "Invalid posed arm length");
                }
            return rig;
        };
        const qsizetype binStart = 20 + qsizetype(jl);
        const auto binSize = word(bytes, binStart);
        require(word(bytes, binStart + 4) == 0x004e4942 &&
                    quint64(binStart) + 8 + binSize == quint64(bytes.size()),
                "Invalid GLB BIN chunk");
        const auto bin = bytes.mid(binStart + 8, binSize);
        require(root["asset"].toObject()["version"] == "2.0" && !root.contains("animations") &&
                    (locomotion.enabled || !root.contains("skins")),
                "Unsupported character glTF profile");
        const auto buffers = root["buffers"].toArray();
        require(buffers.size() == 1 && !buffers[0].toObject().contains("uri") &&
                    integer(buffers[0].toObject()["byteLength"], 0, bin.size()) <= bin.size(),
                "Only embedded character buffers are supported");
        const auto views = root["bufferViews"].toArray();
        auto view = [&](int id) {
            require(id >= 0 && id < views.size(), "Invalid character buffer view");
            const auto v = views[id].toObject();
            require(integer(v["buffer"], 0, 0) == 0, "Unexpected external buffer");
            const auto offset = integer(optional(v, "byteOffset", 0), 0, bin.size());
            const auto length = integer(v["byteLength"], 1, bin.size());
            require(qint64(offset) + length <= bin.size(), "Character buffer view overflow");
            return bin.mid(offset, length);
        };
        const auto accessors = root["accessors"].toArray();
        auto attribute = [&](int id, int width, const QString &type) {
            require(id >= 0 && id < accessors.size(), "Invalid character accessor");
            const auto a = accessors[id].toObject();
            require(integer(a["componentType"], 5126, 5126) == 5126 && a["type"] == type &&
                        !a.contains("sparse") && !a["normalized"].toBool(),
                    "Unsupported accessor format");
            const int count = integer(a["count"], 1, 6000000);
            const int viewId = integer(a["bufferView"], 0, views.size() - 1);
            const auto data = view(viewId);
            require(!views[viewId].toObject().contains("byteStride"),
                    "Export tightly packed character arrays");
            const int offset = integer(optional(a, "byteOffset", 0), 0, data.size());
            require(qint64(offset) + qint64(count) * width * 4 <= data.size(), "Accessor exceeds buffer");
            std::vector<float> values(std::size_t(count) * width);
            for (std::size_t i = 0; i < values.size(); ++i) {
                const auto bits = word(data, offset + qsizetype(i) * 4);
                std::memcpy(&values[i], &bits, 4);
                require(std::isfinite(values[i]) && std::abs(values[i]) <= 10000,
                        "Nonfinite character attribute");
            }
            return values;
        };
        const auto imageList = root["images"].toArray();
        require(imageList.size() <= 32, "Too many character textures");
        qint64 texturePixels = 0;
        for (const auto &value : imageList) {
            const auto image = value.toObject();
            require(!image.contains("uri") && image["mimeType"] == "image/png",
                    "Only embedded PNG is supported");
            auto data = view(integer(image["bufferView"], 0, views.size() - 1));
            QBuffer input(&data);
            input.open(QIODevice::ReadOnly);
            QImageReader reader(&input, "png");
            const auto size = reader.size();
            require(size.width() > 0 && size.height() > 0 && size.width() <= 4096 && size.height() <= 4096,
                    "Character texture dimensions exceed limit");
            texturePixels += qint64(size.width()) * size.height();
            require(texturePixels <= 64 * 1024 * 1024, "Character texture memory budget exceeded");
            auto decoded = reader.read();
            require(!decoded.isNull(), "Could not decode character PNG");
            images.push_back(std::move(decoded));
        }
        const auto textures = root["textures"].toArray();
        const auto materialsJson = root["materials"].toArray();
        require(materialsJson.size() > 0 && materialsJson.size() <= 128, "Invalid material count");
        for (const auto &value : materialsJson) {
            const auto m = value.toObject(), p = m["pbrMetallicRoughness"].toObject();
            const auto factor = p["baseColorFactor"].toArray();
            require(factor.size() == 4, "Missing material base colour");
            CharacterMaterial material;
            material.color = {number(factor[0], 0, 1), number(factor[1], 0, 1), number(factor[2], 0, 1),
                              number(factor[3], 0, 1)};
            if (p.contains("baseColorTexture")) {
                const int t = integer(p["baseColorTexture"].toObject()["index"], 0, textures.size() - 1);
                material.texture = integer(textures[t].toObject()["source"], 0, int(images.size()) - 1);
            }
            const auto mode = optional(m, "alphaMode", "OPAQUE").toString();
            require(mode == "OPAQUE" || mode == "MASK" || mode == "BLEND", "Invalid material alpha mode");
            material.blend = mode == "BLEND";
            material.cutoff = mode == "MASK" ? number(optional(m, "alphaCutoff", .5), 0, 1) : -.1f;
            material.doubleSided = m["doubleSided"].toBool();
            materials.push_back(material);
        }
        const auto meshes = root["meshes"].toArray(), nodes = root["nodes"].toArray();
        std::vector<LocomotionRig> skinRigs;
        std::map<int, int> meshSkins;
        if (locomotion.enabled && !sharedRig) {
            if (!locomotion.coordinated)
                skinRigs.push_back(locomotion);
            for (int i = 0; i < meshes.size(); ++i)
                if (skinnedPose(meshes[i].toObject()["name"].toString())) {
                    meshSkins[i] = locomotion.coordinated ? int(skinRigs.size()) : 0;
                    if (locomotion.coordinated)
                        skinRigs.push_back(rigForPose(meshes[i].toObject()["name"].toString()));
                }
            require(!skinRigs.empty() && skinRigs.size() <= 16, "Invalid skin count");
        }
        require(meshes.size() > 0 && meshes.size() <= 32 &&
                    nodes.size() == meshes.size() + (sharedRig ? int(sourceBind.size()) : int(skinRigs.size()) * locomotion.jointCount),
                "Invalid character pose count");
        for (int i = 0; i < meshes.size(); ++i) {
            const auto n = nodes[i].toObject();
            require(!n.contains("matrix") && !n.contains("translation") && !n.contains("rotation") &&
                        !n.contains("scale") && !n.contains("children") &&
                        integer(n["mesh"], 0, meshes.size() - 1) == i,
                    "Bake character node transforms before export");
            const bool skinned = skinnedPose(meshes[i].toObject()["name"].toString());
            require(skinned ? (sharedRig ? integer(n["skin"],0,0)==0 : integer(n["skin"], 0, int(skinRigs.size()) - 1) == meshSkins.at(i))
                            : !n.contains("skin"),
                    "Invalid pose skin binding");
        }
        if (locomotion.enabled && !sharedRig) {
            const auto skins = root["skins"].toArray();
            require(skins.size() == int(skinRigs.size()), "Invalid locomotion skin count");
            for (int skinIndex = 0; skinIndex < skins.size(); ++skinIndex) {
                const auto &rig = skinRigs[skinIndex];
                const int firstJoint = meshes.size() + skinIndex * rig.jointCount;
                const auto skin = skins[skinIndex].toObject();
                const auto joints = skin["joints"].toArray();
                require(skin["name"] ==
                                (rig.coordinated ? "BOUNDARY_LOCOMOTION_V2" : "BOUNDARY_LOCOMOTION_V1") &&
                            joints.size() == rig.jointCount &&
                            integer(skin["skeleton"], 0, nodes.size() - 1) == firstJoint,
                        "Invalid skin root");
                const auto inverse =
                    attribute(integer(skin["inverseBindMatrices"], 0, accessors.size() - 1), 16, "MAT4");
                require(inverse.size() == std::size_t(rig.jointCount * 16), "Invalid inverse bind matrices");
                for (int i = 0; i < rig.jointCount; ++i) {
                    const int nodeId = firstJoint + i;
                    require(integer(joints[i], 0, nodes.size() - 1) == nodeId, "Invalid joint ordering");
                    const auto n = nodes[nodeId].toObject();
                    require(!n.contains("matrix") && !n.contains("rotation") && !n.contains("scale") &&
                                !n.contains("mesh") && !n.contains("skin"),
                            "Unexpected joint transform");
                    const auto expected =
                        rig.bind[i] - (JointParents[i] < 0 ? QVector3D{} : rig.bind[JointParents[i]]);
                    require((vector(n["translation"]) - expected).length() < .0001f, "Joint bind mismatch");
                    QJsonArray children;
                    for (int j = 0; j < rig.jointCount; ++j)
                        if (JointParents[j] == i)
                            children.append(firstJoint + j);
                    require(n["children"].toArray() == children, "Invalid joint hierarchy");
                    QMatrix4x4 bindInverse;
                    bindInverse.translate(-rig.bind[i]);
                    for (int j = 0; j < 16; ++j)
                        require(std::abs(inverse[i * 16 + j] - bindInverse.constData()[j]) < .0001f,
                                "Invalid inverse bind");
                }
            }
        }
        if (sharedRig) {
            const auto skins=root["skins"].toArray();require(skins.size()==1,"Shared skin count");
            const auto skin=skins[0].toObject();const auto joints=skin["joints"].toArray();
            require(skin["name"]=="BOUNDARY_SHARED_RIG_V1" && joints.size()==int(sourceBind.size()) &&
                        integer(skin["skeleton"],0,nodes.size()-1)==meshes.size(),"Shared skin definition");
            const auto inverse=attribute(integer(skin["inverseBindMatrices"],0,accessors.size()-1),16,"MAT4");
            require(inverse.size()==sourceBind.size()*16,"Shared inverse binds size");
            for (int i=0;i<int(sourceBind.size());++i) {
                const int nodeId=meshes.size()+i;const auto n=nodes[nodeId].toObject();
                require(integer(joints[i],0,nodes.size()-1)==nodeId && !n.contains("matrix") &&
                            !n.contains("rotation") && !n.contains("scale") && !n.contains("mesh") &&
                            !n.contains("skin"),"Shared joint node");
                const auto expected=sourceBind[i]-(sourceParents[i]<0?QVector3D{}:sourceBind[sourceParents[i]]);
                require((vector(n["translation"])-expected).length()<.0001f,"Shared joint translation");
                QJsonArray children;for(int j=i+1;j<int(sourceBind.size());++j)
                    if(sourceParents[j]==i)children.append(meshes.size()+j);
                require(n["children"].toArray()==children,"Shared joint hierarchy");
                QMatrix4x4 m;m.translate(-sourceBind[i]);for(int k=0;k<16;++k)
                    require(std::abs(inverse[i*16+k]-m.constData()[k])<.0001f,"Shared inverse bind");
            }
        }
        // Explicit static packs can reuse identical immutable VBO ranges across poses.
        // Skinned poses keep independent rig validation and storage.
        const bool shareStatic = sharedRig || (manifestVersion == 1 && manifest["shareStaticGeometry"].toBool(false));
        std::map<QByteArray, CharacterPrimitive> staticRanges;
        for (const auto &value : meshes) {
            const auto m = value.toObject();
            const auto key = m["name"].toString();
            require(!key.isEmpty() && !poses.count(key), "Invalid or duplicate pose name");
            CharacterPose pose;
            pose.rig = rigForPose(key);
            if (sharedRig) {
                pose.sourceDrivers=sourceDrivers;
                const auto definition=manifest["poses"].toObject()[key].toObject();
                const auto palette=attribute(integer(definition["sourcePalette"],0,accessors.size()-1),16,"MAT4");
                require(palette.size()==sourceBind.size()*16,"Shared pose palette size");
                for(int i=0;i<int(sourceBind.size());++i) {
                    QMatrix4x4 m;for(int k=0;k<16;++k)m.data()[k]=palette[i*16+k];
                    require(std::abs(m(3,0))+std::abs(m(3,1))+std::abs(m(3,2))+std::abs(m(3,3)-1)<.0001f &&
                                std::abs(m.determinant())>.01f && std::abs(m.determinant())<100,
                            "Invalid shared pose transform");
                    require((m.map(sourceBind[i])).length()<3.f,"Shared posed bone out of bounds");
                    pose.sourcePalette.push_back(m);
                }
            }
            const bool firstPersonSkinned = viewmodelSkin(key);
            const auto primitives = m["primitives"].toArray();
            require(primitives.size() > 0 && primitives.size() <= 128, "Invalid pose primitives");
            for (const auto &value : primitives) {
                const auto p = value.toObject(), a = p["attributes"].toObject();
                // The free hand gets its own bind weights. Never edit a shared range.
                const bool canShare = shareStatic && key != "fp_creed" &&
                    !(key == "fp_rifle" && manifest["name"].toString() == QStringLiteral("克拉蕾"));
                const auto staticKey = QJsonDocument(p).toJson(QJsonDocument::Compact);
                if (canShare && staticRanges.count(staticKey)) {
                    pose.primitives.push_back(staticRanges.at(staticKey));
                    continue;
                }
                require(integer(optional(p, "mode", 4), 4, 4) == 4 && !p.contains("indices") &&
                            !p.contains("targets"),
                        "Export nonindexed, baked character triangles");
                const auto positions = attribute(integer(a["POSITION"], 0, accessors.size() - 1), 3, "VEC3");
                const auto normals = attribute(integer(a["NORMAL"], 0, accessors.size() - 1), 3, "VEC3");
                const auto uv = attribute(integer(a["TEXCOORD_0"], 0, accessors.size() - 1), 2, "VEC2");
                const auto lean = attribute(integer(a["_LEAN"], 0, accessors.size() - 1), 1, "SCALAR");
                const auto count = positions.size() / 3;
                const bool skinned = skinnedPose(key);
                std::vector<float> weights;
                QByteArray joints;
                if (skinned) {
                    weights = attribute(integer(a["WEIGHTS_0"], 0, accessors.size() - 1), 4, "VEC4");
                    const auto j = accessors[integer(a["JOINTS_0"], 0, accessors.size() - 1)].toObject();
                    const int viewId = integer(j["bufferView"], 0, views.size() - 1);
                    require(integer(j["componentType"], 5121, 5121) == 5121 && j["type"] == "VEC4" &&
                                !j.contains("sparse") && !j["normalized"].toBool() &&
                                !views[viewId].toObject().contains("byteStride") &&
                                integer(j["count"], 1, 6000000) == int(count),
                            "Invalid joint attribute");
                    const auto data = view(viewId);
                    const int offset = integer(optional(j, "byteOffset", 0), 0, data.size());
                    require(qint64(offset) + qint64(count) * 4 <= data.size() && weights.size() == count * 4,
                            "Skin accessor exceeds buffer");
                    joints = data.mid(offset, count * 4);
                } else
                    require(!a.contains("JOINTS_0") && !a.contains("WEIGHTS_0"),
                            "Unexpected pose skin arrays");
                require(count % 3 == 0 && normals.size() == positions.size() && uv.size() == count * 2 &&
                            lean.size() == count && vertices.size() + count <= 6000000,
                        "Mismatched pose arrays");
                CharacterPrimitive primitive{int(vertices.size()),
                                             int(count),
                                             integer(p["material"], 0, int(materials.size()) - 1),
                                             {}};
                QVector3D lo{10000, 10000, 10000}, hi{-10000, -10000, -10000};
                for (std::size_t i = 0; i < count; ++i) {
                    require(lean[i] >= 0 && lean[i] <= 1, "Invalid character lean weight");
                    QVector3D position{positions[i * 3], positions[i * 3 + 1], positions[i * 3 + 2]};
                    QVector3D n{normals[i * 3], normals[i * 3 + 1], normals[i * 3 + 2]};
                    require(n.lengthSquared() > .25 && n.lengthSquared() < 2.25, "Invalid character normal");
                    if (key == "fp_rifle" && manifest["name"].toString() == QStringLiteral("克拉蕾"))
                        reshapeKlareiRifleViewmodel(position, n);
                    vertices.push_back({{position.x(), position.y(), position.z()},
                                        {n.x(), n.y(), n.z()},
                                        {uv[i * 2], uv[i * 2 + 1]},
                                        lean[i]});
                    if (skinned) {
                        float sum = 0;
                        for (int k = 0; k < 4; ++k) {
                            const auto joint = static_cast<unsigned char>(joints[int(i * 4 + k)]);
                            const float weight = weights[i * 4 + k];
                            require(joint < (sharedRig ? int(sourceDrivers.size()) : pose.rig.jointCount) && weight >= 0 && weight <= 1,
                                    "Invalid skin influence");
                            if (firstPersonSkinned && weight > 0)
                                require((sharedRig ? sourceDrivers[joint] : joint) >= 15, "First-person mesh must contain only arm influences");
                            vertices.back().joints[k] = joint;
                            vertices.back().weights[k] = weight;
                            sum += weight;
                        }
                        require(std::abs(sum - 1) < .002f, "Skin weights must sum to one");
                    }
                    for (int j = 0; j < 3; ++j) {
                        lo[j] = std::min(lo[j], position[j]);
                        hi[j] = std::max(hi[j], position[j]);
                    }
                }
                primitive.center = (lo + hi) * .5f;
                pose.primitives.push_back(primitive);
                if (canShare)
                    staticRanges.emplace(staticKey, primitive);
            }
            poses.emplace(key, std::move(pose));
        }
        name = manifest["name"].toString();
        require(!name.isEmpty() && name.size() <= 64, "Invalid character display name");
        author = manifest["author"].toString().left(256);
        redistribution = manifest["redistribution"].toBool(false);
        if (manifest.contains("assetSha256"))
            require(manifest["assetSha256"].toString() == assetId,
                    "Character GLB digest differs from manifest");
        const auto bindings = manifest["poses"].toObject();
        for (auto &[key, pose] : poses) {
            const auto binding = bindings[key].toObject();
            if ((key == "world_creed" || key == "fp_creed") && binding.contains("gripCalibration")) {
                require(binding["gripCalibration"].isObject(), "Invalid reverse-grip calibration object");
                const auto grip = binding["gripCalibration"].toObject();
                // Revision 3 uses an anatomically right-handed palm frame.
                // Keep revision 2 for existing privately supplied characters.
                const int gripRevision = integer(grip["revision"], 2, 3);
                const auto axis = [&](const char *field, QVector3D expected) {
                    const auto direction = vector(grip[field]);
                    require(std::abs(direction.length() - 1.f) < .05f &&
                                QVector3D::dotProduct(direction.normalized(), expected) > .9f,
                            "Invalid reverse-grip anatomical axis");
                };
                axis("fingerForward", {0, 0, -1});
                axis("indexMinusPinky", {0, 1, 0});
                axis("palmNormal", {gripRevision == 3 ? -1.f : 1.f, 0, 0});
                pose.hasReverseGripCalibration = true;
            }
            if (binding.contains("leftSupport")) {
                require(binding["leftSupport"].isBool(), "Invalid support-hand policy");
                pose.rig.leftSupport = binding["leftSupport"].toBool();
            }
            pose.gunOrigin = vector(binding["gunOrigin"]);
            pose.rightWrist = vector(binding["wrists"].toObject()["R"]);
            if (manifestVersion >= 3) {
                pose.leftWrist = vector(binding["wrists"].toObject()["L"]);
                pose.leftContact = vector(binding["contacts"].toObject()["L"]);
                pose.hasSupport = binding.contains("supportSocket");
                require(pose.rig.leftSupport || !pose.hasSupport,
                        "Single-hand pose cannot declare a support-hand socket");
                if (pose.hasSupport)
                    pose.supportSocket = vector(binding["supportSocket"]);
                pose.hasRightContact = binding.contains("rightContactSocket");
                if (pose.hasRightContact) {
                    pose.rightContact = vector(binding["contacts"].toObject()["R"]);
                    pose.rightContactSocket = vector(binding["rightContactSocket"]);
                    require(pose.rightContact.length() < 2.5f && pose.rightContactSocket.length() < 2,
                            "Right palm socket out of bounds");
                }
                if (skinnedPose(key))
                    require((pose.rightWrist - pose.rig.bind[17]).length() < .0001f &&
                                (pose.leftWrist - pose.rig.bind[20]).length() < .0001f,
                            "Pose wrist/rig mismatch");
            }
            pose.gunScale = number(binding["gunScale"], .01, 4);
            if (pose.hasRightContact)
                require(
                    (pose.rightContact - pose.gunOrigin - pose.rightContactSocket * pose.gunScale).length() <
                        .002f,
                    "Right palm does not meet its authored grip socket");
            if (binding.contains("dualWield")) {
                require(binding["dualWield"].isBool(), "Invalid dual-wield policy");
                pose.dualWield = binding["dualWield"].toBool();
                if (pose.dualWield) {
                    require(manifestVersion >= 3 && (key == "fp_smg" || key == "world_smg") &&
                                !pose.rig.leftSupport && !pose.hasSupport && pose.hasRightContact,
                            "Dual-wield pose needs two independent grips");
                    pose.leftGunOrigin = vector(binding["leftGunOrigin"]);
                    pose.leftGripSocket = vector(binding["leftGripSocket"]);
                    require(pose.leftGunOrigin.x() < -.05f && pose.gunOrigin.x() > .05f &&
                                (pose.leftGunOrigin - pose.gunOrigin).length() < .8f &&
                                (pose.leftContact - pose.leftGunOrigin - pose.leftGripSocket * pose.gunScale).length() < .002f,
                            "Left palm does not meet its second weapon grip");
                    pose.rig.dualWield = true;
                }
            }
        }
        for (const auto &prefix : {QString("world_"), QString("fp_")})
            for (const auto *suffix : {"sniper", "smg", "rifle", "pistol", "smoke", "frag", "armed"})
                require(poses.count(prefix + suffix), "Incomplete character pose set");

        if(name.startsWith(QStringLiteral("橙发菊花女仆")) && sourceBind.size()==63 &&
           sourceDrivers[9]==20 && sourceDrivers[28]==17){
            auto relaxed=poses.at("world_pistol");
            auto &m=relaxed.sourcePalette;
            for(auto &bone:m)bone.setToIdentity();
            // Align whole palm frames rather than assuming either hand has
            // cardinal bind axes. This rig has different MCP offsets per side.
            for (int hand : {9,28}) {
                const float side = hand==9 ? 1.f : -1.f;
                const auto wrist = sourceBind[hand];
                const QVector3D opening(-side*.296f,1.016f,-.154f);
                const auto up = (wrist-sourceBind[hand+7]).normalized();
                const auto across = sourceBind[hand+4]-sourceBind[hand+13];
                const auto normal = side*QVector3D::crossProduct(across,up).normalized();
                const auto radial = QVector3D::crossProduct(up,normal);
                // Follow the forearm into the lace. The palm faces the thigh
                // and slightly back so all fingertips remain legible in front.
                const auto goalUp = QVector3D(side*.495f,.865f,.16f).normalized();
                const auto goalRadial = QVector3D::crossProduct(
                    goalUp,QVector3D(side*.80f,-.48f,hand==9?.91f:.75f)).normalized();
                const auto goalNormal = QVector3D::crossProduct(goalRadial,goalUp);
                QMatrix4x4 rest,goal;
                rest.setColumn(0,QVector4D(radial,0));
                rest.setColumn(1,QVector4D(up,0));
                rest.setColumn(2,QVector4D(normal,0));
                goal.setColumn(0,QVector4D(goalRadial,0));
                goal.setColumn(1,QVector4D(goalUp,0));
                goal.setColumn(2,QVector4D(goalNormal,0));
                QMatrix4x4 palm;
                palm.translate(opening);
                palm *= goal * rest.transposed();
                // Unequal bind widths; match the two projected spans to
                // Deepseek's 91 mm at rest while leaving the lace untouched.
                palm.scale(hand==9 ? .92f : .88f);
                palm.translate(-wrist);
                m[hand] = palm;

                // Oppose the thumb independently and let the little finger curl
                // most. Pivot around the actual joint of each phalanx, nails
                // included, so rotations accumulate from the knuckle outward.
                constexpr float spread[2][5] = {
                    {-24,-2,0,1.5f,3},{-27,-3,.25f,4,8}
                };
                constexpr float curls[5][3] = {
                    {7,11,16},{6,20,10},{6,24,12},{7,27,14},{11,31,14}
                };
                for (int finger=0;finger<5;++finger) {
                    QMatrix4x4 digit=palm;
                    for (int joint=0;joint<3;++joint) {
                        const int id = hand+1+3*finger+joint;
                        digit.translate(sourceBind[id]);
                        if (joint==0) digit.rotate(side*spread[hand==9 ? 0 : 1][finger],normal);
                        digit.rotate(-curls[finger][joint],radial);
                        if (finger==0 && joint==1) digit.scale(.85f);
                        digit.translate(-sourceBind[id]);
                        m[id]=digit;
                    }
                }
            }
            poses.emplace("lobby_relaxed",std::move(relaxed));
            qInfo("CLAUDE_RELAXED_READY");
        }
        if(name.startsWith(QStringLiteral("紫发龙翼礼裙")) && sourceBind.size()==56 &&
           sourceDrivers[9]==20 && sourceDrivers[28]==17 &&
           sourceDrivers[54]==15 && sourceDrivers[55]==18){
            // Only copy primitive references and the bone palette. Use the original
            // open hands in bind space, never the fingers curled around the pistol.
            auto rest=poses.at("world_pistol");
            auto &m=rest.sourcePalette;
            for(auto &bone:m)bone.setToIdentity();
            auto rigid=[](QVector3D src,QVector3D dst,QQuaternion q){
                QMatrix4x4 t;t.translate(dst);t.rotate(q);t.translate(-src);return t;
            };
            for(int h:{9,28}){
                const float s=h==9?-1.f:1.f;
                const auto a=sourceBind[h-2],b=sourceBind[h-1],c=sourceBind[h];
                const auto arm=QVector3D(s*.082f,-.179f,-.023f).normalized();
                const auto fore=QVector3D(s*.105f,-.205f,-.089f).normalized();
                const auto elbow=a+arm*(b-a).length();
                const auto wrist=elbow+fore*(c-b).length();
                const auto distal=sourceBind[h+7]-c;
                const auto radial=sourceBind[h+4]-sourceBind[h+13];
                const auto goal=QVector3D(.50f*s,-.87f,-.195f);
                // The thumb side travels forward and slightly inward, leaving the
                // backs of the hands visible from the frontal portrait camera.
                const auto front=QVector3D(-.79f*s,-.32f,-1.f);
                const auto qPalm=QQuaternion::fromDirection(goal,front)
                                 *QQuaternion::fromDirection(distal,radial).conjugated();
                // Distribute twist along both bones. The original cuffs follow
                // the forearm, and the long fabric panels hang under gravity.
                const auto swing=QQuaternion::rotationTo(b-a,arm);
                const auto bend=QQuaternion::rotationTo(c-b,fore);
                const auto u=QVector3D::crossProduct(fore,bend.rotatedVector(radial)).normalized();
                const auto v=QVector3D::crossProduct(fore,qPalm.rotatedVector(radial)).normalized();
                const float roll=57.29578f*std::atan2(QVector3D::dotProduct(fore,QVector3D::crossProduct(u,v)),QVector3D::dotProduct(u,v));
                m[h-2]=rigid(a,a,QQuaternion::fromAxisAndAngle(arm,roll*.13f)*swing);
                m[h-1]=rigid(b,elbow,QQuaternion::fromAxisAndAngle(fore,roll*.72f)*bend);
                // Scale around the fixed wrist centre. The forearm and silver
                // bracelet keep their original dimensions.
                m[h].setToIdentity();m[h].translate(wrist);m[h].rotate(qPalm);
                m[h].scale(.95f);m[h].translate(-c);
                m[h==9?55:54]=rigid(b,elbow,QQuaternion::slerp(QQuaternion(),swing,.14f));
                if(h==9)rest.leftWrist=wrist;else rest.rightWrist=wrist;
                // Preserve authored splay. The ring and little fingers settle
                // slightly more than the index, around each actual knuckle.
                const auto radialAxis=(radial-distal*QVector3D::dotProduct(radial,distal)
                                      /distal.lengthSquared()).normalized();
                const auto normal=QVector3D::crossProduct(radialAxis,distal).normalized();
                constexpr float fan[]={-16.f,-3.f,1.f,5.f,9.f};
                constexpr float bends[][3]={{9,11,7},{4,14,8},{7,20,10},{10,23,13},{14,27,16}};
                for(int digit=0;digit<5;digit++){
                    auto chain=m[h];
                    for(int joint=0;joint<3;joint++){
                        const int i=h+1+3*digit+joint;
                        chain.translate(sourceBind[i]);
                        if(!joint)chain.rotate(-fan[digit],normal);
                        chain.rotate(s*bends[digit][joint],radialAxis);
                        chain.translate(-sourceBind[i]);
                        m[i]=chain;
                    }
                }
            }
            poses.emplace("lobby_relaxed",std::move(rest));
            qInfo("DRAGON_RELAXED_READY");
        }
        return true;
    } catch (const std::exception &e) {
        const QString message = QString::fromUtf8(e.what());
        *this = CharacterAsset{};
        error = message;
        return false;
    }
}

bool CharacterRenderer::initialize(const QString &directory) {
    initializeOpenGLFunctions();
    CharacterAsset candidate;
    if (!candidate.load(directory)) {
        m_status = QStringLiteral("加载失败：%1%2")
                       .arg(candidate.error,
                            m_ready ? QStringLiteral("（保留原角色）") : QStringLiteral("（使用基础人物）"));
        return false;
    }
    return upload(std::move(candidate));
}
#include "tidal.inc"
#include "wardrobe.inc"
bool CharacterRenderer::upload(CharacterAsset &&candidate) {
    initializeOpenGLFunctions();
    destroy();
    m_asset = std::move(candidate);
    const bool es = QOpenGLContext::currentContext()->isOpenGLES();
    const QByteArray prefix = es ? "#version 300 es\nprecision highp float;\n" : "#version 330 core\n";
    const auto vertex = prefix + R"(
layout(location=0) in vec3 position;layout(location=1) in vec3 normal;
layout(location=2) in vec2 uv;layout(location=3) in float leanWeight;
layout(location=4) in vec4 joint;layout(location=5) in vec4 weight;
layout(location=6) in vec4 paint;
out vec4 dye;
uniform mat4 joints[96];
uniform float handSlots[96];uniform int throwHands;out float omitPalm;
uniform vec2 castGesture;
uniform mat4 palmFrame;uniform mat4 palmInverse;
uniform int sharedRig;
uniform float garmentJoint[96];
uniform float dragonLining;
uniform float garmentMotion;uniform float garmentWaist;
uniform vec3 garmentOrigin;uniform vec3 garmentForward;uniform vec3 garmentRight;
uniform int garmentDirectRig;
uniform vec3 garmentBindOrigin;uniform vec3 garmentBindForward;
uniform vec2 garmentFrontProfile[8];
uniform vec2 garmentRearProfile[8];
uniform float garmentRearMotion;
uniform vec3 garmentBindRight;
uniform vec4 garmentLegA[4];uniform vec4 garmentLegB[4];
uniform mat4 model;uniform mat4 vp;uniform mat4 leanPose;uniform mat3 normalMatrix;
out vec3 world;out vec3 n;out vec2 texcoord;
float garmentDepth(float y){
    float depth=garmentFrontProfile[0].y;
    for(int i=0;i<7;++i){
        float t=clamp((y-garmentFrontProfile[i].x)/max(.001,garmentFrontProfile[i+1].x-garmentFrontProfile[i].x),0.,1.);
        if(y>=garmentFrontProfile[i].x)
            depth=mix(garmentFrontProfile[i].y,garmentFrontProfile[i+1].y,t);
    }
    return depth;
}
float skirtPush(vec3 p){
    vec2 plane=vec2(dot(p-garmentOrigin,garmentRight),p.y);
    float base=garmentDepth(p.y),push=0.;
    for(int i=0;i<4;++i){
        vec2 a=vec2(dot(garmentLegA[i].xyz-garmentOrigin,garmentRight),garmentLegA[i].y);
        vec2 b=vec2(dot(garmentLegB[i].xyz-garmentOrigin,garmentRight),garmentLegB[i].y);
        vec2 segment=b-a;
        float t=clamp(dot(plane-a,segment)/max(dot(segment,segment),.000001),0.,1.);
        vec4 center=mix(garmentLegA[i],garmentLegB[i],t);
        vec2 separation=plane-mix(a,b,t);
        float r=length(separation);
        // The collision radius stays physical. Only the surrounding cloth
        // transition is wider, especially vertically, to form a draping slope.
        float fadeRadius=length(separation*vec2(1.,.72));
        float fade=1.-smoothstep(center.w+.012,center.w+.16,fadeRadius);
        // Smooth the positive square root at the capsule rim (1.5 cm at q=0).
        // This is an outward rounding, never a smaller collision envelope.
        float q=center.w*center.w-r*r;
        float roundedHeight=sqrt(max(.5*(q+sqrt(q*q+.0000002025)),.0000000001));
        float surface=dot(center.xyz-garmentOrigin,garmentForward)
                      +roundedHeight+.018;
        float needed=max(surface-base,0.)*fade;
        // A conservative C1 maximum: never weaken either leg's clearance,
        // and do not introduce background motion when both fields are zero.
        float largest=max(push,needed);
        float overlap=max(1.-abs(push-needed)/.012,0.);
        push=largest+.003*overlap*overlap*smoothstep(0.,.012,largest);
    }
    float waist=1.-smoothstep(garmentWaist-.24,garmentWaist-.015,p.y);
    // A long direct-skinned skirt must clear the calf right down to its hem.
    // The authored shared-rig treatment remains unchanged.
    float hem=garmentDirectRig==1?1.:smoothstep(garmentWaist-.86,garmentWaist-.70,p.y);
    return min(max(push,0.),.28)*waist*hem;
}
// The dragon gown has a recessed lining behind the right ruffle. Its
// depth can be much smaller than the front profile used by the outer folds.
// Enforce clearance on the already skinned cloth, never on leg vertices.
float liningPush(vec3 p){
    vec2 point=vec2(dot(p-garmentOrigin,garmentRight),p.y);
    float depth=dot(p-garmentOrigin,garmentForward);
    float push=0.;
    // Include the opposite shin when the feet trade support at landing.
    for(int i=0;i<4;++i){
        if(i==2)continue;
        vec4 a=garmentLegA[i],b=garmentLegB[i];
        vec2 start=vec2(dot(a.xyz-garmentOrigin,garmentRight),a.y);
        vec2 line=vec2(dot(b.xyz-a.xyz,garmentRight),b.y-a.y);
        float t=clamp(dot(point-start,line)/max(dot(line,line),.000001),0.,1.);
        vec4 axis=mix(a,b,t);
        vec2 delta=point-start-line*t;
        float radius=axis.w+.012;
        float d=length(delta);
        float target=dot(axis.xyz-garmentOrigin,garmentForward)+radius+.024
                    -.42*d*d/radius;
        float gap=target-depth;
        float needed=max(0.,gap)*smoothstep(0.,.012,gap)*(1.-smoothstep(radius,radius+.085,d));
        push=max(push,needed);
    }
    return .88*push;
}
float rearSkirtPush(vec3 p){
    float base=garmentRearProfile[0].y;
    for(int i=0;i<7;++i){
        float t=clamp((p.y-garmentRearProfile[i].x)/max(.001,garmentRearProfile[i+1].x-garmentRearProfile[i].x),0.,1.);
        if(p.y>=garmentRearProfile[i].x)base=mix(garmentRearProfile[i].y,garmentRearProfile[i+1].y,t);
    }
    vec2 plane=vec2(dot(p-garmentOrigin,garmentRight),p.y);
    float push=0.;
    // The lower-leg pair is sufficient for the rear hem: high thigh/waist
    // deformation would wrongly affect the tail root and the upper dress.
    for(int side=0;side<2;++side){
        int i=side*2+1;
        vec2 a=vec2(dot(garmentLegA[i].xyz-garmentOrigin,garmentRight),garmentLegA[i].y);
        vec2 b=vec2(dot(garmentLegB[i].xyz-garmentOrigin,garmentRight),garmentLegB[i].y);
        vec2 segment=b-a;
        float t=clamp(dot(plane-a,segment)/max(dot(segment,segment),.000001),0.,1.);
        vec4 center=mix(garmentLegA[i],garmentLegB[i],t);
        vec2 separation=plane-mix(a,b,t);
        float r=length(separation),q=center.w*center.w-r*r;
        float fade=1.-smoothstep(center.w+.012,center.w+.16,length(separation*vec2(1.,.72)));
        float roundedHeight=sqrt(max(.5*(q+sqrt(q*q+.0000002025)),.0000000001));
        float surface=-dot(center.xyz-garmentOrigin,garmentForward)+roundedHeight+.022;
        float needed=max(surface-base,0.)*fade;
        float largest=max(push,needed),overlap=max(1.-abs(push-needed)/.012,0.);
        push=largest+.003*overlap*overlap*smoothstep(0.,.012,largest);
    }
    return min(max(push,0.),.18);
}

uniform highp int portrait;
uniform int portraitMaterial;
uniform float idleTime;
uniform vec3 chestShift;
void portraitIdle(inout vec3 p, inout vec3 N) {
    float t=idleTime;
    // Feet stay planted. The upper body, face and accessories ride the same
    // small chest motion. The dragon's hands and pistol move as one unit.
    float upper=smoothstep(.85,1.29,p.y);
    if(portrait==3) upper=max(upper,smoothstep(.20,.32,-p.z)*smoothstep(.83,1.03,p.y));
    // Tuck the skin at the elbow inside the bell sleeve. Work on
    // the skin pass only; leave the exposed forearm and bracelet unchanged.
    // The source body and the arm pass both include a narrow shoulder
    // seam. Do not move the neighbouring wing membrane on joint 3.
    bool shoulderSeam=portraitMaterial==2 && (joint.x==7. || joint.x==26.);
    if(portrait==3 && (portraitMaterial==4 || shoulderSeam) && abs(position.x)>.096 && position.y>1.065 && position.y<1.38){
        float s=sign(position.x);
        vec3 elbow=vec3(.191*s,1.194,-.036);
        vec3 axis=p.y<elbow.y ? vec3(.105*s,-.205,-.089) : vec3(-.082*s,.179,.023);
        vec3 center=elbow+axis*(p.y-elbow.y)/axis.y;
        float w=smoothstep(1.075,1.112,p.y)*(1.-smoothstep(1.305,1.363,p.y));
        w*=smoothstep(.097,.13,abs(position.x));
        float sleeve=smoothstep(1.215,1.255,p.y);
        p.xz=mix(p.xz,center.xz,(.34+.12*sleeve)*w);
        p.z+=mix(.008,-.011,sleeve)*w;
    }
    p+=upper*chestShift;
    bool tail=portrait==2 && paint.a==1. && joint.x==1.;
    bool hair=portrait==3 ? (portraitMaterial==5 || (portraitMaterial==4 && (joint.x==0. || joint.x==5.)))
                          : (paint.a>0. && paint.a<2.5 && !tail);
    if(tail) {
        // Whale tail: the root at the waist is fixed, the trailing fin
        // lags the bend in the shaft. Offset the fin as a whole at its tip.
        float span=length(position.xz-vec2(0.,.06));
        float w=smoothstep(.12,.54,span);
        float swing=1.79*t-1.65*w;
        p+=w*vec3(.014*sin(swing),.029*cos(swing),.021*sin(swing));
    } else if(hair) {
        // The end of each lock follows a delayed breeze. All paired ribbon
        // vertices share positions, so highlights stay on their locks.
        float w=1.-smoothstep(.81,1.49,position.y);
        w*=.25+.75*smoothstep(.08,.24,max(abs(position.x),position.z));
        float wave=1.92*t+3.4*position.y+1.9*position.x;
        float ripple=sin(2.71*t+6.*position.y-4.*position.z);
        p+=w*vec3(.014*sin(wave)+.003*ripple,.003*ripple,.006*cos(wave));
    } else if(portrait==3 && portraitMaterial==2 && joint.x==3.) {
        // Both membranes hinge at the back and turn in opposite directions.
        float side=sign(position.x);
        float reach=abs(position.x)-.165;
        float flex=smoothstep(0.,.20,reach);
        float beat=flex*sin(1.57*t-.9*reach);
        float theta=side*.087*beat;
        float c=cos(theta), s=sin(theta);
        mat2 flap=mat2(c,s,-s,c);
        vec2 anchor=vec2(side*.165,.018);
        p.xz=flap*(p.xz-anchor)+anchor;
        N.xz=flap*N.xz;
        p.y+=.047*beat*reach;
    } else {
        // Coherent across lace, bows and cloth. Fade out toward both boots.
        float hem=(1.-smoothstep(.18,.89,position.y))*smoothstep(.17,.32,length(position.xz));
        float ripple=sin(1.83*t+position.x*3.8+position.y*3.);
        p.xz+=hem*vec2(.0047*ripple,.003*sin(t*1.45-position.x*4.));
    }
}
void main(){omitPalm=0.;
if(throwHands==1)omitPalm=dot(weight,vec4(handSlots[int(joint.x)],handSlots[int(joint.y)],handSlots[int(joint.z)],handSlots[int(joint.w)]));
mat4 skin=weight.x*joints[int(joint.x)]+weight.y*joints[int(joint.y)]
    +weight.z*joints[int(joint.z)]+weight.w*joints[int(joint.w)];
vec4 skinned=skin*vec4(position,1);vec3 sn=(sharedRig==1?transpose(inverse(mat3(skin))):mat3(skin))*normal;
if(garmentMotion>0.){
    float mask=dot(weight,vec4(garmentJoint[int(joint.x)],garmentJoint[int(joint.y)],
                              garmentJoint[int(joint.z)],garmentJoint[int(joint.w)]));
    float front=smoothstep(.025,.12,dot(skinned.xyz-garmentOrigin,garmentForward));
    // Some older 21-joint packs also bind a rear tail to a skirt joint. Require
    // a front-facing REST position as well, so its animation can never move the
    // tail into this cloth field. Sleeves/hands/hair have no garment-joint mask.
    if(garmentDirectRig==1)
        front*=smoothstep(.025,.12,dot(position-garmentBindOrigin,garmentBindForward));
    float strength=mask*front*garmentMotion;
    if(strength>.0001){
        float push=skirtPush(skinned.xyz);
        if(push>.00001){
            const float epsilon=.004;
            float dx=(skirtPush(skinned.xyz+epsilon*garmentRight)-push)/epsilon;
            float dy=(skirtPush(skinned.xyz+vec3(0,epsilon,0))-push)/epsilon;
            vec3 gradient=(garmentRight*dx+vec3(0,dy,0))*strength;
            sn-=gradient*dot(sn,garmentForward);
            skinned.xyz+=garmentForward*(push*strength);
        }
    }
    if(dragonLining>0. && mask>.001){
        vec3 rest=position-garmentBindOrigin;
        float panel=smoothstep(-.035,.012,dot(rest,garmentBindForward));
        panel*=smoothstep(-1.065,-.94,rest.y)*(1.-smoothstep(-.375,-.21,rest.y));
        float blend=mask*panel*dragonLining;
        if(blend>.0001){
            float extra=liningPush(skinned.xyz);
            if(extra>.00001){
                const float eps=.003;
                float dx=(liningPush(skinned.xyz+eps*garmentRight)-extra)/eps;
                float dy=(liningPush(skinned.xyz+vec3(0,eps,0))-extra)/eps;
                float dz=(liningPush(skinned.xyz+eps*garmentForward)-extra)/eps;
                vec3 gradient=(garmentRight*dx+vec3(0,dy,0)+garmentForward*dz)*blend;
                sn-=gradient*dot(sn,garmentForward)/max(.10,1.+blend*dz);
                skinned.xyz+=garmentForward*(extra*blend);
            }
        }
    }
    if(garmentRearMotion>0.){
        vec3 rest=position-garmentBindOrigin;
        // The whale's tail is beside/above this knee-height central panel.
        // REST bounds stay fixed even when its shared skirt bone swings.
        float rear=smoothstep(.025,.12,-dot(rest,garmentBindForward));
        rear*=1.-smoothstep(.22,.28,abs(dot(rest,garmentBindRight)));
        // Clearance is evaluated in the posed frame, but selection is in rest
        // space. The clipped panel near posed y=.50 lies at rest y=.58-.61:
        // include it fully, then fade smoothly before the upper tail/root.
        // A depth-percentile mask is unsuitable here: real layered rear folds
        // themselves extend 5-14 cm behind the conservative inner profile.
        rear*=1.-smoothstep(-.39,-.31,rest.y);
        float rearStrength=mask*rear*garmentRearMotion;
        if(rearStrength>.0001){
            float push=rearSkirtPush(skinned.xyz);
            if(push>.00001){
                const float epsilon=.004;
                float dx=(rearSkirtPush(skinned.xyz+epsilon*garmentRight)-push)/epsilon;
                float dy=(rearSkirtPush(skinned.xyz+vec3(0,epsilon,0))-push)/epsilon;
                vec3 gradient=(garmentRight*dx+vec3(0,dy,0))*rearStrength;
                sn+=gradient*dot(sn,garmentForward);
                skinned.xyz-=garmentForward*(push*rearStrength);
            }
        }
    }
}
if(castGesture.x>0.001){
 vec3 q=(palmInverse*skinned).xyz;
 float pad=(1.-smoothstep(.116,.154,length(q)))*smoothstep(.023,.065,-q.z);
 float tip=pad*smoothstep(-.007,.028,-q.x);
 float thumb=smoothstep(.022,.046,q.y);
 vec3 extension=vec3(.013-.025*thumb,q.y*.22,-.054+.034*thumb);
 skinned.xyz+=mat3(palmFrame)*extension*castGesture.x*tip;
}
if(abs(castGesture.y)>.0001){
 float back=smoothstep(.08,.31,skinned.z)*smoothstep(.49,1.05,skinned.y)*(1.-smoothstep(1.28,1.68,skinned.y));
 float cloth=smoothstep(.225,.42,abs(skinned.x))*smoothstep(.72,1.16,skinned.y)*(1.-smoothstep(1.5,1.71,skinned.y));
 skinned.x+=castGesture.y*(.055*back+.018*cloth);
 skinned.z-=castGesture.y*.05*cloth*sign(skinned.x);
}
vec4 p=mix(skinned,leanPose*skinned,leanWeight);
if(portrait!=0)portraitIdle(p.xyz,sn);
world=(model*p).xyz;n=normalMatrix*mix(sn,mat3(leanPose)*sn,leanWeight);
dye=vec4(paint.rgb/255.,paint.a);
if(paint.a==2.){
    // View-facing sub-millimetre strips follow both endpoints of a
    // sampled curve, including when the character is seen in profile.
    vec3 sideways=cross(vec3(vp[0][2],vp[1][2],vp[2][2]),n);
    world+=sideways*inversesqrt(max(1.e-8,dot(sideways,sideways)))*uv.x;
}
texcoord=uv;gl_Position=vp*vec4(world,1);}
)";
    const auto fragment = prefix + R"(
in float omitPalm;in vec4 dye;in vec3 world;in vec3 n;in vec2 texcoord;out vec4 fragColor;
uniform sampler2D baseTexture;uniform int textured;uniform vec4 baseColor;
uniform highp int portrait;
uniform int relaxedLight;uniform float cutoff;uniform float fogEnabled;uniform vec3 eye;
void main(){if(omitPalm>.35)discard;vec4 texel=textured==1?texture(baseTexture,texcoord):vec4(1);
float alpha=texel.a*baseColor.a;if(alpha<max(cutoff,0.01))discard;
if(portrait!=0){
    // The camera looks along +Z, hence the screen-left key is +X.
    vec3 V=normalize(eye-world);
    vec3 N=normalize(n);
    if(dot(N,V)<0.)N=-N;
    vec3 base=dye.a<.5?texel.rgb*baseColor.rgb:dye.rgb;
    if(dye.a>2.5 && dye.a<3.5) base*=texel.rgb*1.135;
    float key=max(0.,dot(N,normalize(vec3(.55,.73,-.68))));
    float edge=pow(1.-clamp(dot(N,V),0.,1.),2.7);
    float side=.42+.58*max(dot(N,normalize(vec3(-.8,.52,.26))),0.);
    vec3 color=base*(vec3(.861,.872,.905)+key*vec3(.197,.175,.145));
    // The painted cheeks already include blush and occlusion. A softer
    // diffuse response keeps the two normal islands at the jaw continuous.
    if(portrait==2 && world.y>1.36 && dye.a<.5){
        float cheek=smoothstep(.53,.83,base.r)*smoothstep(.015,.095,base.r-base.b);
        color=mix(color,base*vec3(1.,.993,1.008),cheek*.92);
    }
    color+=vec3(.116,.195,.265)*side*edge*(1.-.72*clamp(base,0.,1.));
    // Strand vertex normals are tangents, not surface normals.
    if(dye.a>1.5 && dye.a<2.5)color=base*1.02;
    fragColor=vec4(color,alpha);return;
}
if(dye.a>.5){
    vec3 N=normalize(n);
    float key=abs(dot(N,normalize(vec3(.42,.76,-.5))));
    float rim=pow(1.-abs(dot(N,normalize(eye-world))),3.);
    vec3 surface=dye.rgb;
    if(dye.a<1.5)surface=surface*(.875+.17*key)+vec3(.038,.041,.06)*rim;
    else if(dye.a<2.5)surface*=1.025;
    else if(dye.a<3.5)surface*=texel.rgb*(1.02+.17*key)+vec3(.009,.008,.013)*rim;
    else surface*=.80+.235*key+.04*rim;
    float fog=clamp((1.-exp(-length(world-eye)*.006))*fogEnabled,0.,.7);
    fragColor=vec4(mix(surface,vec3(.12,.19,.25),fog),alpha);return;
}
if(relaxedLight==1){
  vec3 N=normalize(n);
  float rim=pow(1.-abs(N.z),3.);
  fragColor=vec4(texel.rgb*baseColor.rgb*(.89+.16*dot(N,normalize(vec3(.45,.7,-.6))))+vec3(.035,.04,.065)*rim,1.);
  return;
}
vec3 facingN=n*(gl_FrontFacing?1.0:-1.0);
vec3 normal=normalize(facingN);
float diffuse=max(dot(normal,vec3(-.342,.831,.440)),0.0);
if(fogEnabled<0.5){
    vec3 srgb=max(texel.rgb,vec3(0));
    vec3 linear=srgb*srgb*baseColor.rgb;
    float hemi=clamp(normal.y*.5+.5,0.0,1.0);
    float shade=.56+.32*diffuse+.12*hemi;
    float rim=(1.0-clamp(abs(normal.z),0.0,1.0));rim*=rim;
    vec3 lit=sqrt(max(linear*shade,vec3(0)))+rim*vec3(.035,.055,.065);
    fragColor=vec4(lit,alpha);return;
}
vec3 linear=pow(max(texel.rgb,vec3(0)),vec3(2.2))*baseColor.rgb;
vec3 lit=pow(linear*(.78+.22*diffuse),vec3(1.0/2.2));
float fog=clamp((1.0-exp(-length(world-eye)*.006))*fogEnabled,0.0,.7);
fragColor=vec4(mix(lit,vec3(.12,.19,.25),fog),alpha);}
)";
    if (!m_program.addShaderFromSourceCode(QOpenGLShader::Vertex, vertex) ||
        !m_program.addShaderFromSourceCode(QOpenGLShader::Fragment, fragment) || !m_program.link() ||
        !m_vao.create() || !m_buffer.create()) {
        m_status = QStringLiteral("角色图形初始化失败：%1").arg(m_program.log());
        destroy();
        return false;
    }
    m_vao.bind();
    m_buffer.bind();
    m_buffer.setUsagePattern(QOpenGLBuffer::StaticDraw);
    // The baked whale pack has hard wrist weights on alternating ruffle
    // vertices. Keep the cloth on its own forearm to avoid long slivers.
    auto bladePose=m_asset.poses.find("fp_creed");
    if(m_asset.name.startsWith(QStringLiteral("鲸尾")) && bladePose!=m_asset.poses.end() &&
       bladePose->second.sourcePalette.empty() && bladePose->second.primitives.size()==6){
        auto &cloth=bladePose->second.primitives.front();
        const auto &rig=bladePose->second.rig;
        auto &vertices=m_asset.vertices;
        // On the high-detail pack the decorative cuff and the dark
        // undersleeve are separate islands in this non-indexed primitive.
        // The cuff is tilted relative to the bind forearm. Recenter its
        // fitted axis and taper the hidden layer to clear the trim.
        if(cloth.count==98478 && bladePose->second.primitives[1].count==33600){
            const auto axis=(rig.bind[16]-rig.bind[17]).normalized();
            const auto adjust=QQuaternion::rotationTo({.465f,-.323f,.824f},axis);
            for(int k=0;k<cloth.count;++k){
                auto &v=vertices[cloth.first+k];
                auto offset=QVector3D(v.position[0],v.position[1],v.position[2])-rig.bind[17];
                if(k<6123){
                    offset=adjust.rotatedVector(offset-QVector3D(-.00385f,.00095f,.00254f));
                    const float t=QVector3D::dotProduct(offset,axis);
                    const float back=smoothBand(.059f,.087f,t);
                    const auto radial=offset-axis*t;
                    const auto rim=radial.normalized()*.0345f;
                    offset=axis*(.013f+.82f*t+(.083f-t)*.90f*back)+
                           radial*(.87f*(1-back))+rim*back;
                    const auto normal=adjust.rotatedVector({v.normal[0],v.normal[1],v.normal[2]});
                    for(int n=0;n<3;++n)v.normal[n]=normal[n];
                }else{
                    const float t=QVector3D::dotProduct(offset,axis);
                    const auto radial=offset-axis*t;
                    if(t<-.012f || t>.15f || radial.lengthSquared()>.005f)continue;
                    offset=axis*(t+.024f*(1-smoothBand(0,.08f,t)))+
                           radial*(.73f+.27f*smoothBand(.06f,.097f,t));
                }
                const auto point=rig.bind[17]+offset;
                for(int n=0;n<3;++n)v.position[n]=point[n];
            }
            const auto &lining=bladePose->second.primitives[1];
            for(int k=lining.first;k<lining.first+lining.count;++k){
                auto &v=vertices[k];
                const auto offset=QVector3D(v.position[0],v.position[1],v.position[2])-rig.bind[17];
                const auto t=QVector3D::dotProduct(offset,axis);
                const auto radial=offset-axis*t;
                if(t<-.02f || t>.16f || radial.lengthSquared()>.003f)continue;
                const auto point=rig.bind[17]+offset-radial*(.25f*(1-smoothBand(.087f,.16f,t)));
                for(int n=0;n<3;++n)v.position[n]=point[n];
            }
        }
        int next=cloth.first;
        for(int i=cloth.first;i<cloth.first+cloth.count;i+=3){
            QVector3D p[3];
            float nearest=1.f;
            for(int k=0;k<3;++k){
                auto &v=vertices[i+k];
                p[k]={v.position[0],v.position[1],v.position[2]};
                nearest=std::min({nearest,(p[k]-rig.bind[17]).length(),(p[k]-rig.bind[20]).length()});
                if(v.weights[0]>.999f && (v.joints[0]==17 || v.joints[0]==20))--v.joints[0];
            }
            // Some triangles already bridge the open cuff in the baked pose.
            // Discard only anomalous spans at the rim, never the hand mesh.
            // The fitted cuff has valid long faces across its button placket.
            // Clipping them opens holes into the lining during a wrist roll.
            const float rimLimit=cloth.count==98478 && i-cloth.first<6123 ? .032f : .056f;
            if(nearest<rimLimit && std::max({(p[0]-p[1]).length(),(p[1]-p[2]).length(),
                                         (p[0]-p[2]).length()})>.019f)continue;
            for(int k=0;k<3;++k)vertices[next++]=vertices[i+k];
        }
        cloth.count=next-cloth.first;
    }
    m_freeHand=bladePose!=m_asset.poses.end() && free_hand::fitMesh(m_asset,bladePose->second);
    // The baked Deepseek world mesh has an open left hand. Use the calibrated
    // first-person finger geometry for both hands during arrival and remote pistol poses.
    if(m_asset.name.startsWith(QStringLiteral("鲸尾女仆可爱版")) &&
       m_asset.poses.count("fp_pistol") && m_asset.poses.count("world_pistol")){
        auto staged=m_asset.poses.at("world_pistol");
        const auto &fp=m_asset.poses.at("fp_pistol");
        if(staged.sourcePalette.empty() && fp.primitives.size()==6){
            auto &vertices=m_asset.vertices;
            for(auto &dst:staged.primitives){
                if(dst.material<3 || dst.material>6)continue;
                const auto &part=fp.primitives[dst.material-1];
                if(part.material!=dst.material)continue;
                dst.first=int(vertices.size());dst.count=part.count;
                const auto shift=staged.rightWrist-fp.rightWrist;
                for(int i=0;i<part.count;++i){
                    auto vert=vertices[part.first+i];
                    for(int k=0;k<3;++k)vert.position[k]+=shift[k];
                    for(int k=0;k<4;++k){vert.joints[k]=17;vert.weights[k]=k==0?1.f:0.f;}
                    vertices.push_back(vert);
                }
            }
            m_asset.poses.emplace("entry_pistol",std::move(staged));
        }
    }
    std::vector<quint32> indices;
    const bool blue=m_asset.assetId=="c01ff59f6ec9fe2607bacaef6ee51d0d312589ad8b0c8f5b6ccdbafee5023d4c";
    const bool amber=m_asset.assetId=="5db5bef4627dc7acefe2e98047479a99d17f82ed4ab94b29f98d1e1b8928c229";
    if(blue||amber){
        try{
            applyWardrobe(m_asset,blue,indices);
            require(m_elements.create() && m_elements.bind(),"Index buffer creation failed");
            m_elements.allocate(indices.data(),int(indices.size()*4));
        }catch(const std::exception &e){
            qWarning()<<"WARDROBE_ERROR"<<e.what();m_vao.release();m_buffer.release();destroy();
            m_status=QString::fromUtf8(e.what());return false;
        }
    }
    // Cache a conservative inner front surface. Every cloth layer receives the
    // same displacement field later, so collision correction does not flatten
    // the source pleats/flowers onto a capsule or change their UV coordinates.
    for (const auto &[key, pose] : m_asset.poses) {
        if (!key.startsWith("world_") || !pose.rig.enabled || !pose.rig.coordinated)
            continue;
        const bool directRig = pose.sourcePalette.empty();
        auto right = pose.rig.bind[2] - pose.rig.bind[6];
        right.setY(0);
        if (right.lengthSquared() < .0001f)
            continue;
        right.normalize();
        const auto forward = QVector3D::crossProduct({0, 1, 0}, right).normalized();
        const auto waist = pose.rig.bind[1];
        const float low = waist.y() - .76f, step = .78f / 7.f;
        std::array<std::vector<float>, 8> samples, rearSamples;
        const bool rearEnabled = directRig && m_asset.name.startsWith(QStringLiteral("鲸尾女仆"));
        for (const auto &primitive : pose.primitives)
            for (int i = primitive.first; i < primitive.first + primitive.count; i += 12) {
                const auto &v = m_asset.vertices[primitive.indexed?indices[i]:quint32(i)];
                float cloth = 0;
                for (int k = 0; k < 4; ++k) {
                    const int driver = directRig ? v.joints[k] : pose.sourceDrivers[v.joints[k]];
                    if (driver == 10 || driver == 11)
                        cloth += v.weights[k];
                }
                if (cloth < .95f)
                    continue;
                const QVector3D rest(v.position[0], v.position[1], v.position[2]);
                // Format 3 has already baked its per-pose rest positions. Format
                // 4 retains the authored rest mesh plus its source-bone palette.
                QVector3D p = directRig ? rest : QVector3D{};
                if (!directRig)
                    for (int k = 0; k < 4; ++k)
                        p += pose.sourcePalette[v.joints[k]].map(rest) * v.weights[k];
                const float depth = QVector3D::dotProduct(p - waist, forward);
                if (rearEnabled && depth < -.08f && p.y() < waist.y() - .40f &&
                    std::abs(QVector3D::dotProduct(p - waist, right)) < .22f &&
                    p.y() >= low - .05f) {
                    const int bin = std::clamp(int(std::lround((p.y() - low) / step)), 0, 7);
                    rearSamples[bin].push_back(-depth);
                }
                if (depth < .08f || std::abs(QVector3D::dotProduct(p - waist, right)) > .22f ||
                    p.y() < low - .05f || p.y() > low + 7 * step + .05f)
                    continue;
                const int bin = std::clamp(int(std::lround((p.y() - low) / step)), 0, 7);
                samples[bin].push_back(depth);
            }
        std::array<QVector2D, 8> profile;
        int valid = 0;
        for (int i = 0; i < 8; ++i) {
            profile[i].setX(low + i * step);
            if (samples[i].size() < 8)
                continue;
            const auto middle = samples[i].begin() + samples[i].size() / 10;
            std::nth_element(samples[i].begin(), middle, samples[i].end());
            profile[i].setY(*middle);
            ++valid;
        }
        if (valid < 5)
            continue;
        for (int i = 0; i < 8; ++i)
            if (profile[i].y() <= 0) {
                int nearest = -1;
                for (int j = 0; j < 8; ++j)
                    if (profile[j].y() > 0 && (nearest < 0 || std::abs(j - i) < std::abs(nearest - i)))
                        nearest = j;
                profile[i].setY(profile[nearest].y());
            }
        m_garmentProfiles.emplace(key, profile);
        if (rearEnabled) {
            std::array<QVector2D, 8> rear;
            int rearValid = 0;
            for (int i = 0; i < 8; ++i) {
                rear[i].setX(low + i * step);
                if (rearSamples[i].size() < 8)
                    continue;
                const auto inner = rearSamples[i].begin() + rearSamples[i].size() / 10;
                std::nth_element(rearSamples[i].begin(), inner, rearSamples[i].end());
                rear[i].setY(*inner);
                ++rearValid;
            }
            if (rearValid >= 3) {
                for (int i = 0; i < 8; ++i)
                    if (rear[i].y() <= 0) {
                        int nearest = -1;
                        for (int j = 0; j < 8; ++j)
                            if (rear[j].y() > 0 && (nearest < 0 || std::abs(j-i) < std::abs(nearest-i)))
                                nearest = j;
                        rear[i].setY(rear[nearest].y());
                    }
                m_garmentRearProfiles.emplace(key, rear);
            }
        }
    }
    m_buffer.allocate(m_asset.vertices.data(), int(m_asset.vertices.size() * sizeof(CharacterVertex)));
    const int widths[]{3, 3, 2, 1};
    const std::size_t offsets[]{offsetof(CharacterVertex, position), offsetof(CharacterVertex, normal),
                                offsetof(CharacterVertex, uv), offsetof(CharacterVertex, lean)};
    for (int i = 0; i < 4; ++i) {
        glEnableVertexAttribArray(i);
        glVertexAttribPointer(i, widths[i], GL_FLOAT, GL_FALSE, sizeof(CharacterVertex),
                              reinterpret_cast<void *>(offsets[i]));
    }
    glEnableVertexAttribArray(4);
    glVertexAttribPointer(4, 4, GL_UNSIGNED_BYTE, GL_FALSE, sizeof(CharacterVertex),
                          reinterpret_cast<void *>(offsetof(CharacterVertex, joints)));
    glEnableVertexAttribArray(5);
    glVertexAttribPointer(5, 4, GL_FLOAT, GL_FALSE, sizeof(CharacterVertex),
                          reinterpret_cast<void *>(offsetof(CharacterVertex, weights)));
    glEnableVertexAttribArray(6);
    glVertexAttribPointer(6,4,GL_UNSIGNED_BYTE,GL_FALSE,sizeof(CharacterVertex),
                          reinterpret_cast<void *>(offsetof(CharacterVertex,paint)));
    m_buffer.release();
    m_vao.release();
    for (const auto &image : m_asset.images) {
        auto texture = std::make_unique<QOpenGLTexture>(image);
        texture->setMinificationFilter(QOpenGLTexture::LinearMipMapLinear);
        texture->setMagnificationFilter(QOpenGLTexture::Linear);
        texture->setWrapMode(QOpenGLTexture::Repeat);
        m_textures.push_back(std::move(texture));
    }
    std::vector<CharacterVertex>().swap(m_asset.vertices);
    std::vector<QImage>().swap(m_asset.images);
    m_ready = true;
    m_status = QStringLiteral("%1 · 贴图已加载 · %2 · 私有资源")
                   .arg(m_asset.name, m_asset.locomotion.coordinated ? QStringLiteral("协调持枪动作")
                                      : m_asset.locomotion.enabled   ? QStringLiteral("腿部骨骼动画")
                                                                     : QStringLiteral("旧版静态姿态"));
    return true;
}
void CharacterRenderer::destroy() {
    m_ready = false;
    m_textures.clear();
    m_garmentProfiles.clear();
    m_garmentRearProfiles.clear();
    if (m_vao.isCreated())
        m_vao.destroy();
    if(m_elements.isCreated())m_elements.destroy();
    if (m_buffer.isCreated())
        m_buffer.destroy();
    m_program.removeAllShaders();
}
void CharacterRenderer::useBasic() {
    destroy();
    m_asset = {};
    m_status = QStringLiteral("基础人物 · 未加载外部角色");
}
std::map<QString, QString> characterLibrary(const QStringList &roots) {
    std::map<QString, QString> result;
    int legacyHashes = 0;
    auto add = [&](const QString &path) {
        if (result.size() >= 64)
            return;
        QFile meta(QDir(path).filePath("character.json"));
        if (!meta.open(QIODevice::ReadOnly) || meta.size() > 1024 * 1024)
            return;
        const auto manifest = QJsonDocument::fromJson(meta.readAll()).object();
        auto id = manifest["assetSha256"].toString();
        if (id.isEmpty() && manifest["format"].toInt() == 1 && manifest["poses"].toObject().size() == 14 &&
            legacyHashes < 4) {
            QFile glb(QDir(path).filePath("character.glb"));
            if (glb.open(QIODevice::ReadOnly) && glb.size() >= 28 && glb.size() <= 256 * 1024 * 1024) {
                ++legacyHashes;
                QCryptographicHash hash(QCryptographicHash::Sha256);
                if (hash.addData(&glb))
                    id = QString::fromLatin1(hash.result().toHex());
            }
        }
        if (id.isEmpty() || !fps::validAppearanceId(id.toStdString()) ||
            !QFile::exists(QDir(path).filePath("character.glb")))
            return;
        result.emplace(id, QDir(path).absolutePath());
    };
    for (const auto &root : roots.mid(0, 8)) {
        add(root);
        const QDir directory(root);
        const auto children =
            directory.entryInfoList(QDir::Dirs | QDir::NoDotAndDotDot | QDir::NoSymLinks, QDir::Name);
        for (const auto &child : children.mid(0, 64))
            add(child.absoluteFilePath());
    }
    return result;
}

void CharacterRenderer::setLobbyTime(float seconds) {
    // A negative time closes the preview pass, including for frozen test poses.
    m_lobbyTime = seconds;
    if (seconds < 0.f) return;
    static const float fixed = []() {
        bool ok = false;
        float t = qgetenv("FPS_LOBBY_TIME").toFloat(&ok);
        return ok && std::isfinite(t) ? t : -1.f;
    }();
    if (fixed >= 0.f) m_lobbyTime = fixed;
    const float t = m_lobbyTime;
    const float cycle = t*1.69f + .11f*std::sin(t*.74f);
    const float breath = std::sin(cycle) + .12f*std::sin(2.f*cycle);
    m_lobbyShift = QVector3D(.0046f*std::sin(.98f*t),.0048f*breath,-.0034f*breath);
}
void CharacterRenderer::draw(const QString &key, const QMatrix4x4 &model, const QMatrix4x4 &vp, QVector3D eye,
                             float lean, bool viewmodel, const GaitState *gait, const QMatrix4x4 *action,
                             float chestYaw, const MeleeGesture *gesture, const JointPalette *viewArms, float freeHandPull,bool farDetail,float uncurl,float trailing) {
    if (!m_ready || !m_asset.poses.count(key))
        return;
    const auto leanPose = upperBodyPose(lean);
    m_vao.bind();
    m_program.bind();
    m_program.setUniformValue("model", model);
    m_program.setUniformValue("vp", vp);
    m_program.setUniformValue("normalMatrix", model.normalMatrix());
    m_program.setUniformValue("leanPose", leanPose);
    const auto &pose = m_asset.poses.at(key);
    auto palette = locomotionPalette(pose.rig, !viewmodel && gait ? *gait : GaitState{}, pose.gunOrigin);
    if(key=="lobby_relaxed"){for(auto &bone:palette)bone.setToIdentity();}
    else if(viewArms)palette=*viewArms;
    else if (viewmodel && key == "fp_creed")
        palette = meleeViewmodelBase(pose.rig, std::move(palette), pose.gunOrigin, pose.gunScale);
    else if (key == "world_creed")
        palette = meleeWorldGuardBase(pose.rig, std::move(palette));
    if (action) {
        if (gesture)
            palette = meleeUpperPalette(pose.rig, std::move(palette), *action, *gesture);
        else
            palette = meleeUpperPalette(pose.rig, std::move(palette), *action, chestYaw);
    }
    m_program.setUniformValue("sharedRig",pose.sourcePalette.empty()?0:1);
    m_program.setUniformValue("garmentMotion", 0.f);
    m_program.setUniformValue("garmentRearMotion", 0.f);
    const auto garmentProfile = m_garmentProfiles.find(key);
    const float dragonLining = !viewmodel && gait &&
        m_asset.name.startsWith(QStringLiteral("紫发龙翼礼裙")) ?
        std::clamp(1.65f * std::max({gait->jump, gait->weight, gait->cushion, gait->crouch}), 0.f, 1.f) : 0.f;
    m_program.setUniformValue("dragonLining", dragonLining);
    const float clothWeight = gait ? std::max(gait->weight, gait->jump) : 0;
    if (!viewmodel && gait && clothWeight > .00001f && garmentProfile != m_garmentProfiles.end()) {
        const bool directRig = pose.sourcePalette.empty();
        std::array<float, 96> garmentJoints{};
        if (directRig)
            garmentJoints[10] = garmentJoints[11] = 1.f;
        else
            for (std::size_t i = 0; i < pose.sourceDrivers.size(); ++i)
                garmentJoints[i] = pose.sourceDrivers[i] == 10 || pose.sourceDrivers[i] == 11 ? 1.f : 0.f;
        auto bindRight = pose.rig.bind[2] - pose.rig.bind[6];
        bindRight.setY(0);
        bindRight.normalize();
        const auto bindForward = QVector3D::crossProduct({0, 1, 0}, bindRight).normalized();
        auto forward = palette[1].mapVector(bindForward);
        forward.setY(0);
        forward.normalize();
        const auto right = QVector3D::crossProduct(forward, {0, 1, 0}).normalized();
        const auto origin = palette[1].map(pose.rig.bind[1]);
        std::array<QVector2D, 8> currentProfile;
        for (int i = 0; i < 8; ++i) {
            auto rest = pose.rig.bind[1] + bindForward * garmentProfile->second[i].y();
            rest.setY(garmentProfile->second[i].x());
            const auto a = palette[10].map(rest), b = palette[11].map(rest);
            currentProfile[i] = {(a.y() + b.y()) * .5f,
                std::min(QVector3D::dotProduct(a - origin, forward), QVector3D::dotProduct(b - origin, forward))};
        }
        std::array<QVector4D, 4> legA, legB;
        for (int side = 0; side < 2; ++side) {
            const int h = side == 0 ? 2 : 6, k = h + 1, f = h + 2;
            const auto hip = palette[h].map(pose.rig.bind[h]);
            const auto knee = palette[k].map(pose.rig.bind[k]);
            const auto ankle = palette[f].map(pose.rig.bind[f]);
            legA[2 * side] = QVector4D(hip, directRig ? .072f : .068f);
            legB[2 * side] = QVector4D(knee, directRig ? .070f : .065f);
            legA[2 * side + 1] = QVector4D(knee, directRig ? .070f : .065f);
            legB[2 * side + 1] = QVector4D(ankle, directRig ? .055f : .045f);
        }
        m_program.setUniformValueArray("garmentJoint", garmentJoints.data(), 96, 1);
        m_program.setUniformValueArray("garmentFrontProfile", currentProfile.data(), 8);
        m_program.setUniformValueArray("garmentLegA", legA.data(), 4);
        m_program.setUniformValueArray("garmentLegB", legB.data(), 4);
        m_program.setUniformValue("garmentMotion", std::clamp(clothWeight, 0.f, 1.f));
        m_program.setUniformValue("garmentOrigin", origin);
        m_program.setUniformValue("garmentForward", forward);
        m_program.setUniformValue("garmentRight", right);
        m_program.setUniformValue("garmentWaist", origin.y());
        m_program.setUniformValue("garmentDirectRig", directRig ? 1 : 0);
        m_program.setUniformValue("garmentBindOrigin", pose.rig.bind[1]);
        m_program.setUniformValue("garmentBindForward", bindForward);
        const auto rearProfile = m_garmentRearProfiles.find(key);
        if (directRig && rearProfile != m_garmentRearProfiles.end()) {
            std::array<QVector2D, 8> currentRear;
            for (int i = 0; i < 8; ++i) {
                auto rest = pose.rig.bind[1] - bindForward * rearProfile->second[i].y();
                rest.setY(rearProfile->second[i].x());
                const auto a = palette[10].map(rest), b = palette[11].map(rest);
                currentRear[i] = {(a.y()+b.y())*.5f,
                    std::min(-QVector3D::dotProduct(a-origin,forward),-QVector3D::dotProduct(b-origin,forward))};
            }
            m_program.setUniformValueArray("garmentRearProfile", currentRear.data(), 8);
            m_program.setUniformValue("garmentBindRight", bindRight);
            m_program.setUniformValue("garmentRearMotion", std::clamp(clothWeight, 0.f, 1.f));
        }
    }
    if(pose.tidal||key=="lobby_relaxed")tidalBones(key,pose,palette,m_program);
    if (pose.sourcePalette.empty())
        m_program.setUniformValueArray("joints", palette.data(), LocomotionJointCount);
    else {
        std::vector<QMatrix4x4> expanded;expanded.reserve(pose.sourcePalette.size());
        for(std::size_t i=0;i<pose.sourcePalette.size();++i)
            expanded.push_back(palette[pose.sourceDrivers[i]]*pose.sourcePalette[i]);
        m_program.setUniformValueArray("joints",expanded.data(),int(expanded.size()));
    }
    const bool detailed=uncurl<0;
    m_program.setUniformValue("throwHands",int(detailed));
    if(detailed){
        float slotsForGrip[96]={};
        int n=pose.sourceDrivers.empty()?LocomotionJointCount:int(pose.sourceDrivers.size());
        for(int k=0;k<n;k++){
            int d=pose.sourceDrivers.empty()?k:pose.sourceDrivers[k];
            slotsForGrip[k]=(d==17||d==20);
        }
        if(m_freeHand&&key=="fp_creed"&&n<=88)
           for(int k=0;k<8;k++)slotsForGrip[n+k]=k!=6;
        m_program.setUniformValueArray("handSlots",slotsForGrip,96,1);
    }
    m_program.setUniformValue("castGesture",QVector2D(uncurl,trailing));
    if(uncurl>.001f){
        auto m=palette[17];m.translate(pose.rig.bind[17]);m_program.setUniformValue("palmFrame",m);
        m_program.setUniformValue("palmInverse",m.inverted());
    }
    if(m_freeHand && key=="fp_creed")
        free_hand::animate(m_program,pose,palette[20],palette[19],palette[17],freeHandPull);
    m_program.setUniformValue("eye", eye);
    // 0 is the normal game pass, 1 Claude, 2 Deepseek, 3 Chat GPT.
    int portrait=0;
    if(m_lobbyTime>=0.f && !viewmodel){
        if(key=="lobby_relaxed") portrait=m_asset.name.startsWith(QStringLiteral("紫发龙翼"))?3:
            m_asset.name.startsWith(QStringLiteral("鲸尾"))?2:1;
        else if(key=="world_pistol" && m_asset.name.startsWith(QStringLiteral("紫发龙翼"))) portrait=3;
    }
    m_program.setUniformValue("portrait",portrait);
    if(portrait){
        m_program.setUniformValue("idleTime",m_lobbyTime);
        m_program.setUniformValue("chestShift",m_lobbyShift);
    }
    m_program.setUniformValue("relaxedLight",key=="lobby_relaxed"?1:0);
    m_program.setUniformValue("fogEnabled", viewmodel ? 0.f : 1.f);
    m_program.setUniformValue("baseTexture", 0);
    const auto &part = m_asset.poses.at(key);
    std::vector<const CharacterPrimitive *> transparent;
    auto drawPart = [&](const CharacterPrimitive &primitive) {
        const auto &mat = m_asset.materials.at(primitive.material);
        if (mat.doubleSided)
            glDisable(GL_CULL_FACE);
        else
            glEnable(GL_CULL_FACE);
        if(portrait==3) m_program.setUniformValue("portraitMaterial",primitive.material);
        m_program.setUniformValue("baseColor", mat.color);
        m_program.setUniformValue("cutoff", mat.cutoff);
        m_program.setUniformValue("textured", mat.texture >= 0 ? 1 : 0);
        if (mat.texture >= 0)
            m_textures.at(mat.texture)->bind(0);
        if(primitive.indexed)
            glDrawElements(GL_TRIANGLES,primitive.count,GL_UNSIGNED_INT,reinterpret_cast<const void *>(size_t(primitive.first)*4));
        else glDrawArrays(GL_TRIANGLES, primitive.first, primitive.count);
    };
    glDisable(GL_BLEND);
    glDepthMask(GL_TRUE);
    for (const auto &primitive : (farDetail&&!part.distant.empty()?part.distant:part.primitives))
        if (m_asset.materials.at(primitive.material).blend)
            transparent.push_back(&primitive);
        else
            drawPart(primitive);
    std::sort(transparent.begin(), transparent.end(), [&](const auto *a, const auto *b) {
        return (model.map(a->center) - eye).lengthSquared() > (model.map(b->center) - eye).lengthSquared();
    });
    glEnable(GL_BLEND);
    glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
    glDepthMask(GL_FALSE);
    for (const auto *primitive : transparent)
        drawPart(*primitive);
    glDepthMask(GL_TRUE);
    glDisable(GL_BLEND);
    glEnable(GL_CULL_FACE);
    glBindTexture(GL_TEXTURE_2D, 0);
    m_program.release();
    m_vao.release();
}
QMatrix4x4 CharacterRenderer::weaponPose(const QString &key, const GaitState &state) const {
    const auto &pose = m_asset.poses.at(key);
    if (m_lobbyTime >= 0.f && key=="world_pistol" &&
        m_asset.name.startsWith(QStringLiteral("紫发龙翼"))) {
        QMatrix4x4 lift;
        lift.translate(m_lobbyShift);
        return lift * locomotionWeaponPose(pose.rig, state, pose.gunOrigin);
    }
    return locomotionWeaponPose(pose.rig, state, pose.gunOrigin);
}
QMatrix4x4 CharacterRenderer::meleeWeaponPose(const QString &key, const GaitState &state,
                                              const QMatrix4x4 &action, float chestYaw) const {
    const auto &pose = m_asset.poses.at(key);
    auto base = locomotionPalette(pose.rig, key == "fp_creed" ? GaitState{} : state, pose.gunOrigin);
    if (key == "fp_creed")
        base = meleeViewmodelBase(pose.rig, std::move(base), pose.gunOrigin, pose.gunScale);
    else if (key == "world_creed")
        base = meleeWorldGuardBase(pose.rig, std::move(base));
    const auto animated = meleeUpperPalette(pose.rig, base, action, chestYaw);
    return pose.rig.coordinated ? animated[17] : action * weaponPose(key, state);
}
QMatrix4x4 CharacterRenderer::meleeWeaponPose(const QString &key, const GaitState &state,
                                              const QMatrix4x4 &action, const MeleeGesture &gesture) const {
    const auto &pose = m_asset.poses.at(key);
    auto base = locomotionPalette(pose.rig, key == "fp_creed" ? GaitState{} : state, pose.gunOrigin);
    if (key == "fp_creed")
        base = meleeViewmodelBase(pose.rig, std::move(base), pose.gunOrigin, pose.gunScale);
    else if (key == "world_creed")
        base = meleeWorldGuardBase(pose.rig, std::move(base));
    const auto animated = meleeUpperPalette(pose.rig, base, action, gesture);
    // Follow the final hand, including limited wrist swing and forearm roll,
    // rather than a translation-only correction of the raw animation target.
    return pose.rig.coordinated ? animated[17] : action * weaponPose(key, state);
}
} // namespace fps::visual
