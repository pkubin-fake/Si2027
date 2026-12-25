#pragma once
#include "aimpose.h"
#include "appsettings.h"
#include "character.h"
#include "damagefeedback.h"
#include "mesh.h"
#include "relativemouse.h"
#include "remoteinput.h"
#include "session.h"
#include "touchinput.h"
#include "weaponasset.h"
#include <QElapsedTimer>
#include <QOpenGLBuffer>
#include <QOpenGLFunctions>
#include <QOpenGLFramebufferObject>
#include <QOpenGLShaderProgram>
#include <QOpenGLTexture>
#include <QOpenGLVertexArrayObject>
#include <QOpenGLWidget>
#include <QSet>
#include <QTimer>
#include <QVector>
#include <memory>

class QPushButton;
class QPainter;
class QDialog;
namespace fps {
class GameWidget final : public QOpenGLWidget, protected QOpenGLFunctions {
  public:
    explicit GameWidget(QWidget *parent = nullptr);
    ~GameWidget() override;
    void connectTo(const QString &host, quint16 port, const QString &name);
    bool graphicsReady() const { return m_ready; }
    QString graphicsInfo() const { return m_graphics; }
    void resetBenchmarkStats();
    QString benchmarkStats() const;
    Session &session() { return m_session; }
    void setCharacterPreview(bool active);
    void setCharacterPreviewMotion(int motion);
    // Force a mode from the command line; Auto is available in Settings.
    void setTouchControls(bool enabled);

  protected:
    bool event(QEvent *) override;
    void initializeGL() override;
    void paintGL() override;
    void resizeGL(int, int) override;
    void keyPressEvent(QKeyEvent *) override;
    void keyReleaseEvent(QKeyEvent *) override;
    void mousePressEvent(QMouseEvent *) override;
    void mouseReleaseEvent(QMouseEvent *) override;
    void mouseMoveEvent(QMouseEvent *) override;
    void focusOutEvent(QFocusEvent *) override;

  private:
    friend int runUiTests(const QString &);
    friend int runCharacterSelectionTests(const QString &, const QString &);
    friend int runLocomotionUiTests(const QString &, const QString &);
    friend int runWeaponAssetUiTests(const QString &, const QString &);
    friend int runBuiltinWeaponUiTests(const QString &);
    friend int runMeleeUiTests(const QString &, const QString &);
    friend int runTouchUiTests(const QString &);
    static constexpr double MinSensitivity = .0001, MaxSensitivity = 3., DefaultSensitivity = .15;
    static constexpr int SensitivitySteps = 2000;
    static double sensitivityFromSlider(int step);
    static int sliderFromSensitivity(double sensitivity);
    void setSensitivity(double sensitivity);
    struct Range {
        int first = 0, count = 0;
    };
    void tick();
    void capture();
    void release(bool finishCalibration = false);
    void applyMouseDelta(QPointF delta);
    void settings(bool connection = true);
    void togglePause();
    void selectWeapon(WeaponKind kind);
    void selectMelee();
    void toggleScope();
    bool scopeActive() const;
    double viewFov() const;
    void rebuild();
    void draw(const QString &mesh, const QMatrix4x4 &model, QVector3D tint = {1, 1, 1}, float glow = 0,
              float opacity = 1);
    QWidget *skillSettings(QWidget *parent);
    QWidget *characterSettings(QDialog &dialog, bool &showCharacter);
    QWidget *weaponSettings(QDialog &dialog);
    bool selectRifleDirectory(const QString &directory);
    void useBasicRifle();
    void drawWeapon(WeaponKind kind, const QMatrix4x4 &model, bool hands = false, float reloadProgress = 0,
                    float recoil = 0);
    bool selectCharacterDirectory(const QString &directory);
    void useBasicCharacter();
    void refreshCharacterLibrary(); // Current GL context required when clearing cached renderers.
    visual::CharacterRenderer *remoteCharacter(const QString &assetId);
    void drawThrowPreview();
    void throwableHud(QPainter &);
    void hud(QPainter &p);
    QPointF project(Vec3 position) const;
    bool visible(Vec3 position) const;
    void layoutButtons();
    enum class ControlMode { Auto, Touch, Mouse };
    bool controlsActive() const { return m_captured || m_remoteInput.captured() || m_touchDriving; }
    bool touchPlayable() const;
    void setControlMode(ControlMode mode);
    void layoutTouchControls();
    void paintTouchControls(QPainter &);
    bool handleTouch(QEvent *);
    void consumeTouchInput();
    void applyTouchDelta(QPointF delta);
    QWidget *touchSettings(QWidget *parent);
    void toggleCharacterPreview();
    void drawCharacter(const QString &pose, const QMatrix4x4 &model, const QMatrix4x4 &vp, float lean = 0,
                       bool viewmodel = false);
    visual::CharacterRenderer m_character;
    visual::WeaponAsset m_rifle;
    QString m_riflePath, m_rifleStatus;
    QString m_characterPath;
    std::map<QString, QString> m_characterPaths;
    std::map<QString, std::unique_ptr<visual::CharacterRenderer>> m_remoteCharacters;
    QSet<QString> m_missingCharacters;
    bool m_characterPreview = false;
    double m_characterOrbit = 0;
    QPointF m_characterDrag;
    std::map<Id, visual::Locomotion> m_locomotion;
    visual::Locomotion m_previewLocomotion;
    QVector3D m_previewPosition;
    int m_previewMotion = 0;
    float m_previewJump = 0;
    Session m_session;
    QTimer m_timer;
    QElapsedTimer m_clock;
    RelativeMouse m_mouse{this};
    RemoteInput m_remoteInput{this};
    DamageFeedback m_damageFeedback;
    QString m_windowToken, m_mouseMessage;
    bool m_captureOnRelease = false, m_captureWhenRunning = false,
         m_calibrationRequested = false, m_calibrating = false;
    bool m_qtMouseHaveLast = false, m_qtMouseWarpPending = false;
    QPointF m_qtMouseLast;
    double m_calibrationX = 0;
    quint64 m_captureTicket = 0;
    QOpenGLShaderProgram m_program;
    bool m_simpleShader = false;
    bool m_lowDetail = false;
    bool m_lowDetailActors = false;
    bool m_lowDetailViewmodel = false;
    bool m_disableHud = false;
    float m_renderScale = 1.f;
    std::unique_ptr<QOpenGLFramebufferObject> m_sceneFramebuffer;
    std::array<std::unique_ptr<QOpenGLTexture>, 3> m_weaponTextures;
    QOpenGLBuffer m_buffer{QOpenGLBuffer::VertexBuffer};
    QOpenGLVertexArrayObject m_vao;
    std::map<QString, Range> m_ranges;
    QMatrix4x4 m_projection, m_view;
    Vec3 m_eye{0, EyeHeight, 18};
    double m_cameraLean = 0;
    WeaponKind m_selectedWeapon = WeaponKind::Rifle;
    bool m_scoped = false, m_rightDown = false, m_reloadRequested = false;
    bool m_melee = false;
    double m_meleePreviewTime = 0;
    visual::AimTransition m_aim;
    SkillTriggers m_skillRequested{};
    bool m_primaryPressed = false, m_primaryReleased = false, m_cancelSkillRequested = false;
    bool m_ready = false, m_captured = false, m_fire = false, m_menu = false, m_jumpRequested = false;
    ControlMode m_controlMode = ControlMode::Auto;
    bool m_touchEnabled = false, m_touchDriving = false;
    double m_touchSensitivity = .28;
    TouchInput m_touch;
    std::vector<TouchControl> m_touchControls;
    std::map<int, QPushButton *> m_touchUiButtons;
    QSet<int> m_keys;
    double m_yaw = 0, m_pitch = 0, m_sensitivity = DefaultSensitivity, m_mouseVerticalScale = 1,
           m_fov = 78, m_recoil = 0,
           m_hitFlash = 0, m_hitText = 0;
    double m_fps = 0, m_fpsTime = 0;
    int m_frames = 0;
    bool m_benchmarkActive = false;
    QElapsedTimer m_benchmarkWall;
    QVector<double> m_benchmarkPaintMs;
    QVector<double> m_benchmarkFrameIntervalMs;
    QVector<double> m_benchmarkTickMs;
    qint64 m_benchmarkLastPaintNs = 0;
    quint64 m_benchmarkDrawCalls = 0;
    quint64 m_benchmarkVertices = 0;
    Id m_lastShots = 0, m_lastHits = 0;
    std::uint64_t m_mapRevision = 0;
    QString m_graphics, m_error;
    Phase m_phase = Phase::Ready;
    bool m_lastUiOnline = false;
    QPushButton *m_start = nullptr, *m_pause = nullptr, *m_readyButton = nullptr, *m_settings = nullptr;
};
int runUiTests(const QString &capturePath);
} // namespace fps
