#pragma once
#include "locomotion.h"
#include "weapons.h"
#include <QImage>
#include <QMatrix4x4>
#include <QOpenGLBuffer>
#include <QOpenGLFunctions>
#include <QOpenGLShaderProgram>
#include <QOpenGLTexture>
#include <QOpenGLVertexArrayObject>
#include <QStringList>
#include <QVector2D>
#include <QVector3D>
#include <QVector4D>
#include <array>
#include <map>
#include <memory>
#include <vector>

namespace fps::visual {
struct MeleeGesture;
struct CharacterVertex {
    float position[3], normal[3], uv[2], lean;
    std::uint8_t joints[4]{0, 0, 0, 0};
    float weights[4]{1, 0, 0, 0};
    std::uint8_t paint[4]{255,255,255,0};
};
struct CharacterMaterial {
    QVector4D color{1, 1, 1, 1};
    int texture = -1;
    bool blend = false, doubleSided = false;
    float cutoff = .1f;
};
struct CharacterPrimitive {
    int first = 0, count = 0, material = 0;
    QVector3D center;
    bool indexed=false;
};
struct CharacterPose {
    QVector3D gunOrigin;
    QVector3D rightWrist;
    QVector3D rightContact, rightContactSocket;
    bool hasRightContact = false;
    QVector3D leftWrist, leftContact, supportSocket;
    bool hasSupport = false;
    bool dualWield = false;
    QVector3D leftGunOrigin, leftGripSocket;
    // Old packs remain valid for guns, but their knife may have been baked
    // against the wrist axis instead of the finger/knuckle frame.
    bool hasReverseGripCalibration = false;
    float gunScale = 1;
    LocomotionRig rig;
    // Full-resolution shared rest mesh: authored bones follow the 21-joint gait rig.
    std::vector<int> sourceDrivers;
    std::vector<QMatrix4x4> sourcePalette;
    std::vector<CharacterPrimitive> primitives,distant;
    bool tidal=false;
};
// Bounded baked poses with optional validated 12-joint or coordinated 21-joint skins.
// General glTF animation clips, arbitrary skeletons and node transforms remain unsupported.
struct CharacterAsset {
    std::vector<CharacterVertex> vertices;
    std::vector<CharacterMaterial> materials;
    std::vector<QImage> images;
    std::map<QString, CharacterPose> poses;
    QString name, author, assetId, error;
    bool redistribution = false;
    // Authored complete first-person sleeves/hands need no legacy cover geometry.
    // Missing metadata keeps old clipped packs compatible.
    bool completeFirstPersonArms = false;
    bool needsLegacyArmFill(WeaponKind kind) const {
        return !completeFirstPersonArms && (kind == WeaponKind::Smg || kind == WeaponKind::Pistol);
    }
    LocomotionRig locomotion;
    bool load(const QString &directory);
};
QString characterPose(WeaponKind kind, const QString &held = {}, bool primed = false);
QString characterDirectory();
std::map<QString, QString> characterLibrary(const QStringList &roots);

class CharacterRenderer : protected QOpenGLFunctions {
  public:
    void setLobbyTime(float seconds);
    bool initialize(const QString &directory);
    bool upload(CharacterAsset &&candidate);
    void useBasic(); // Called with the widget's context current.
    void destroy();  // Called with the widget's context current.
    bool ready() const { return m_ready; }
    const QString &status() const { return m_status; }
    const CharacterAsset &asset() const { return m_asset; }
    const CharacterPose &pose(const QString &key) const { return m_asset.poses.at(key); }
    QMatrix4x4 weaponPose(const QString &key, const GaitState &state) const;
    QMatrix4x4 meleeWeaponPose(const QString &key, const GaitState &state, const QMatrix4x4 &action,
                               float chestYaw) const;
    QMatrix4x4 meleeWeaponPose(const QString &key, const GaitState &state, const QMatrix4x4 &action,
                               const MeleeGesture &gesture) const;
    void draw(const QString &key, const QMatrix4x4 &model, const QMatrix4x4 &vp, QVector3D eye,
              float lean = 0, bool viewmodel = false, const GaitState *gait = nullptr,
              const QMatrix4x4 *action = nullptr, float chestYaw = 0, const MeleeGesture *gesture = nullptr,
              const JointPalette *viewArms = nullptr, float freeHandPull = 0, bool farDetail=false, float uncurl=0, float trailing=0);

  private:
    QOpenGLBuffer m_elements{QOpenGLBuffer::IndexBuffer};
    float m_lobbyTime = -1.f;
    QVector3D m_lobbyShift;
    bool m_freeHand = false;
    bool m_ready = false;
    QString m_status;
    CharacterAsset m_asset;
    QOpenGLShaderProgram m_program;
    QOpenGLBuffer m_buffer{QOpenGLBuffer::VertexBuffer};
    QOpenGLVertexArrayObject m_vao;
    std::vector<std::unique_ptr<QOpenGLTexture>> m_textures;
    // Rest-front cloth depth from direct 21-joint or authored shared-rig meshes;
    // runtime clearance never changes the source geometry, UVs or textures.
    std::map<QString, std::array<QVector2D, 8>> m_garmentProfiles;
    // Only the lower central rear panel of the direct-rig whale skirt. The
    // side/rear tail shares skirt weights, so it must not use this field.
    std::map<QString, std::array<QVector2D, 8>> m_garmentRearProfiles;
};
} // namespace fps::visual
