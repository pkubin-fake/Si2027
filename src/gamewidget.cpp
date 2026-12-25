#include "gamewidget.h"
#include "shot_effect.h"
#include "builtinmelee.h"
#include "builtinweapons.h"
#include "damageoverlay.h"
#include "equipment.h"
#include "meleepose.h"
#include "meleeviewmodel.h"
#include <QApplication>
#include <QComboBox>
#include <QCursor>
#include <QDebug>
#include <QDialog>
#include <QDialogButtonBox>
#include <QDoubleSpinBox>
#include <QFile>
#include <QFormLayout>
#include <QHBoxLayout>
#include <QKeyEvent>
#include <QLabel>
#include <QLineEdit>
#include <QMouseEvent>
#include <QOpenGLExtraFunctions>
#include <QPainter>
#include <QPainterPath>
#include <QPointingDevice>
#include <QPushButton>
#include <QSettings>
#include <QScrollArea>
#include <QSignalBlocker>
#include <QSlider>
#include <QSpinBox>
#include <QTabWidget>
#include <QTextBrowser>
#include <QUuid>
#include <QVBoxLayout>
#include <QVector2D>
#include <QVector4D>
#include <algorithm>
#include <cstddef>

namespace fps {
namespace {
QVector3D qv(Vec3 p) {
    return {float(p.x), float(p.y), float(p.z)};
}
QString phaseName(Phase p) {
    switch (p) {
    case Phase::Ready:
        return QStringLiteral("准备中");
    case Phase::Running:
        return QStringLiteral("训练进行中");
    case Phase::Paused:
        return QStringLiteral("已暂停");
    case Phase::Finished:
        return QStringLiteral("本轮结束");
    }
    return {};
}
QString weaponMesh(WeaponKind kind) {
    return QStringLiteral("weapon_%1").arg(int(kind));
}
QString upperMesh(WeaponKind kind) {
    return QStringLiteral("upper_%1").arg(int(kind));
}
} // namespace
double GameWidget::sensitivityFromSlider(int step) {
    if (step <= 0)
        return MinSensitivity;
    if (step >= SensitivitySteps)
        return MaxSensitivity;
    return MinSensitivity * std::exp(std::log(MaxSensitivity / MinSensitivity) * step / SensitivitySteps);
}
int GameWidget::sliderFromSensitivity(double value) {
    if (!std::isfinite(value))
        value = DefaultSensitivity;
    value = std::clamp(value, MinSensitivity, MaxSensitivity);
    return int(std::lround(std::log(value / MinSensitivity) / std::log(MaxSensitivity / MinSensitivity) *
                           SensitivitySteps));
}
void GameWidget::setSensitivity(double value) {
    if (!std::isfinite(value))
        return;
    m_sensitivity = std::clamp(value, MinSensitivity, MaxSensitivity);
    appSettings().setValue("mouse/rawSensitivity", m_sensitivity);
}
GameWidget::GameWidget(QWidget *parent) : QOpenGLWidget(parent) {
    if (qEnvironmentVariableIntValue("FPS_BOARD_PARTIAL_UPDATE") != 0)
        setUpdateBehavior(QOpenGLWidget::PartialUpdate);
    if (qEnvironmentVariableIntValue("FPS_BOARD_OPAQUE_WIDGET") != 0) {
        setAttribute(Qt::WA_OpaquePaintEvent);
        setAttribute(Qt::WA_NoSystemBackground);
        setAutoFillBackground(false);
    }
    bool sensitivityOk = false;
    const double savedSensitivity = appSettings().value("mouse/rawSensitivity", .15).toDouble(&sensitivityOk);
    if (sensitivityOk && std::isfinite(savedSensitivity) && savedSensitivity >= MinSensitivity &&
        savedSensitivity <= MaxSensitivity)
        m_sensitivity = savedSensitivity;
    m_windowToken = "fps-" + QUuid::createUuid().toString(QUuid::Id128);
    setWindowTitle(QStringLiteral("边界竞技场 · 第一人称 3D v0.26.8 [%1]").arg(m_windowToken));
    resize(1280, 800);
    setMinimumSize(800, 480);
    setAttribute(Qt::WA_AcceptTouchEvents);
    const int savedMode = appSettings().value("input/controlMode", 0).toInt();
    m_controlMode = savedMode >= 0 && savedMode <= 2 ? ControlMode(savedMode) : ControlMode::Auto;
    for (const auto *device : QInputDevice::devices())
        if (device->type() == QInputDevice::DeviceType::TouchScreen)
            m_touchEnabled = true;
    if (m_controlMode != ControlMode::Auto)
        m_touchEnabled = m_controlMode == ControlMode::Touch;
    bool touchSensitivityOk = false;
    const double touchSensitivity = appSettings().value("touch/sensitivity", .28).toDouble(&touchSensitivityOk);
    if (touchSensitivityOk && std::isfinite(touchSensitivity))
        m_touchSensitivity = std::clamp(touchSensitivity, .03, 1.2);
    bool verticalScaleOk = false;
    const double verticalScale =
        qEnvironmentVariable("FPS_MOUSE_VERTICAL_SCALE", "1").toDouble(&verticalScaleOk);
    if (verticalScaleOk && std::isfinite(verticalScale))
        m_mouseVerticalScale = std::clamp(verticalScale, .1, 2.0);
    setFocusPolicy(Qt::StrongFocus);
    setMouseTracking(true);
    m_mouse.motion = [this](QPointF delta) {
        if (!m_remoteInput.captured())
            applyMouseDelta(delta);
    };
    m_mouse.button = [this](bool down) {
        if (m_captured && !m_calibrating && !m_menu) {
            if (down && !m_fire)
                m_primaryPressed = true;
            if (!down && m_fire)
                m_primaryReleased = true;
            m_fire = down;
        }
    };
    m_mouse.rightButton = [this](bool down) {
        if (down && !m_rightDown)
            toggleScope();
        m_rightDown = down;
    };
    m_mouse.altPressed = [this] { release(true); };
    m_mouse.captureChanged = [this](bool active) {
        m_captured = active;
        m_qtMouseHaveLast = false;
        m_qtMouseWarpPending = false;
        m_fire = false;
        m_jumpRequested = false;
        m_reloadRequested = m_rightDown = m_scoped = false;
        m_skillRequested = {};
        m_primaryPressed = m_primaryReleased = m_cancelSkillRequested = false;
        if (active) {
            setCursor(Qt::BlankCursor);
            if (m_mouse.usesQtEvents())
                QTimer::singleShot(0, this, [this] {
                    if (!m_captured || !m_mouse.usesQtEvents())
                        return;
                    const QPointF center(width() * .5, height() * .5);
                    m_qtMouseLast = center;
                    m_qtMouseHaveLast = m_qtMouseWarpPending = true;
                    QCursor::setPos(mapToGlobal(center.toPoint()));
                });
        } else {
            unsetCursor();
            m_calibrating = false;
            m_keys.clear();
            m_session.stop();
        }
        update();
    };
    m_mouse.failed = [this](QString reason) {
        m_mouseMessage = reason;
        m_calibrating = m_calibrationRequested = false;
        update();
    };
    m_remoteInput.motion = [this](QPointF delta) { applyMouseDelta(delta); };
    m_remoteInput.button = [this](bool down) {
        if (controlsActive() && !m_calibrating && !m_menu) {
            if (down && !m_fire)
                m_primaryPressed = true;
            if (!down && m_fire)
                m_primaryReleased = true;
            m_fire = down;
        }
    };
    m_remoteInput.rightButton = [this](bool down) {
        if (down && !m_rightDown)
            toggleScope();
        m_rightDown = down;
    };
    m_remoteInput.captureChanged = [this](bool active) {
        m_keys.clear();
        m_fire = m_rightDown = false;
        if (active && m_session.online() &&
            (m_session.view().phase == Phase::Ready || m_session.view().phase == Phase::Finished))
            m_session.request("start");
        // Releasing the Windows clip must also release the server-side X11
        // grab. Otherwise the Windows cursor is free but the VNC game still
        // believes it owns FPS control.
        if (!active && (m_captured || m_mouse.pending() || m_mouse.ownsNativeGrab()))
            m_mouse.release();
        m_mouseMessage = active
            ? QStringLiteral("Windows 原始输入已接管：WASD 可组合，Alt / Esc / F10 释放。")
            : m_remoteInput.status();
        update();
    };
    auto button = [&](const QString &text) {
        auto *b = new QPushButton(text, this);
        b->setFocusPolicy(Qt::NoFocus);
        b->setStyleSheet("QPushButton{background:#203b4c;color:#e2edf1;border:1px solid "
                         "#4c6977;border-radius:6px;padding:7px;}QPushButton:hover{background:#31576b;}"
                         "QPushButton:disabled{color:#687a85;}");
        return b;
    };
    m_start = button(QStringLiteral("开始训练"));
    m_pause = button(QStringLiteral("暂停"));
    m_readyButton = button(QStringLiteral("结束本轮"));
    m_settings = button(QStringLiteral("连接 / 设置"));
    connect(m_start, &QPushButton::clicked, this, [this] {
        release();
        // Wait until the server confirms Running and until Qt has released the
        // button's implicit pointer grab. A local desktop still uses a second
        // scene click; VNC enters control directly from Start.
        m_captureWhenRunning = m_mouse.configuredForVnc() && !m_touchEnabled;
        m_session.request("start");
    });
    connect(m_pause, &QPushButton::clicked, this, [this] { togglePause(); });
    connect(m_readyButton, &QPushButton::clicked, this, [this] {
        release();
        m_session.request("ready");
    });
    connect(m_settings, &QPushButton::clicked, this, [this] { settings(true); });
    layoutButtons();
    m_clock.start();
    m_timer.setTimerType(Qt::PreciseTimer);
    bool renderIntervalOk = false;
    const int requestedRenderInterval =
        qEnvironmentVariableIntValue("FPS_RENDER_INTERVAL_MS", &renderIntervalOk);
    // The normal desktop cadence remains 8 ms. A software-rendered remote
    // desktop may explicitly request a lower cadence to avoid saturating CPU.
    m_timer.setInterval(renderIntervalOk ? std::clamp(requestedRenderInterval, 8, 50) : 8);
    connect(&m_timer, &QTimer::timeout, this, [this] { tick(); });
    m_timer.start();
}
GameWidget::~GameWidget() {
    release();
    if (context()) {
        makeCurrent();
        m_character.destroy();
        for (auto &[id, character] : m_remoteCharacters) {
            (void)id;
            character->destroy();
        }
        m_remoteCharacters.clear();
        for (auto &texture : m_weaponTextures)
            texture.reset();
        m_sceneFramebuffer.reset();
        m_vao.destroy();
        m_buffer.destroy();
        m_program.removeAllShaders();
        doneCurrent();
    }
}
void GameWidget::connectTo(const QString &host, quint16 port, const QString &name) {
    release();
    m_damageFeedback.reset();
    m_yaw = m_pitch = 0;
    m_lastHits = m_lastShots = 0;
    m_session.connectTo(host, port, name);
}
void GameWidget::resetBenchmarkStats() {
    m_benchmarkPaintMs.clear();
    m_benchmarkPaintMs.reserve(4096);
    m_benchmarkFrameIntervalMs.clear();
    m_benchmarkFrameIntervalMs.reserve(4096);
    m_benchmarkTickMs.clear();
    m_benchmarkTickMs.reserve(4096);
    m_benchmarkLastPaintNs = 0;
    m_benchmarkDrawCalls = 0;
    m_benchmarkVertices = 0;
    m_benchmarkWall.restart();
    m_benchmarkActive = true;
}
QString GameWidget::benchmarkStats() const {
    if (!m_benchmarkActive || m_benchmarkPaintMs.isEmpty() || !m_benchmarkWall.isValid())
        return QStringLiteral("BENCH_RESULT invalid=1");
    auto ordered = m_benchmarkPaintMs;
    std::sort(ordered.begin(), ordered.end());
    auto frameIntervals = m_benchmarkFrameIntervalMs;
    std::sort(frameIntervals.begin(), frameIntervals.end());
    auto tickTimes = m_benchmarkTickMs;
    std::sort(tickTimes.begin(), tickTimes.end());
    double total = 0;
    for (double value : ordered)
        total += value;
    const auto p99Index = std::size_t(std::llround((ordered.size() - 1) * .99));
    const auto intervalP99Index = frameIntervals.isEmpty()
                                      ? std::size_t(0)
                                      : std::size_t(std::llround((frameIntervals.size() - 1) * .99));
    const auto tickP99Index = tickTimes.isEmpty()
                                  ? std::size_t(0)
                                  : std::size_t(std::llround((tickTimes.size() - 1) * .99));
    double intervalTotal = 0;
    for (double value : frameIntervals)
        intervalTotal += value;
    double tickTotal = 0;
    for (double value : tickTimes)
        tickTotal += value;
    const double elapsedSeconds = m_benchmarkWall.elapsed() / 1000.0;
    return QStringLiteral(
               "BENCH_RESULT frames=%1 elapsed_s=%2 fps=%3 paint_avg_ms=%4 paint_p99_ms=%5 paint_max_ms=%6 draw_avg=%7 vertices_avg=%8 render_scale=%9 frame_interval_avg_ms=%10 frame_interval_p99_ms=%11 ticks=%12 tick_avg_ms=%13 tick_p99_ms=%14")
        .arg(ordered.size())
        .arg(elapsedSeconds, 0, 'f', 3)
        .arg(ordered.size() / std::max(.001, elapsedSeconds), 0, 'f', 3)
        .arg(total / ordered.size(), 0, 'f', 3)
        .arg(ordered[int(p99Index)], 0, 'f', 3)
        .arg(ordered.back(), 0, 'f', 3)
        .arg(double(m_benchmarkDrawCalls) / ordered.size(), 0, 'f', 1)
        .arg(double(m_benchmarkVertices) / ordered.size(), 0, 'f', 1)
        .arg(m_renderScale, 0, 'f', 2)
        .arg(frameIntervals.isEmpty() ? 0. : intervalTotal / frameIntervals.size(), 0, 'f', 3)
        .arg(frameIntervals.isEmpty() ? 0. : frameIntervals[int(intervalP99Index)], 0, 'f', 3)
        .arg(tickTimes.size())
        .arg(tickTimes.isEmpty() ? 0. : tickTotal / tickTimes.size(), 0, 'f', 3)
        .arg(tickTimes.isEmpty() ? 0. : tickTimes[int(tickP99Index)], 0, 'f', 3);
}
void GameWidget::initializeGL() {
    initializeOpenGLFunctions();
    m_graphics = QStringLiteral("%1 · %2").arg(
        QString::fromLatin1(reinterpret_cast<const char *>(glGetString(GL_RENDERER))),
        QString::fromLatin1(reinterpret_cast<const char *>(glGetString(GL_VERSION))));
    const bool es = context()->isOpenGLES();
    const QByteArray prefix = es ? "#version 300 es\nprecision highp float;\n" : "#version 330 core\n";
    const QByteArray vertex = prefix + R"(
layout(location=0) in vec3 position;
layout(location=1) in vec3 normal;
layout(location=2) in vec3 color;
layout(location=3) in vec2 uv;
layout(location=4) in vec3 material;
uniform mat4 model;uniform mat4 vp;uniform mat3 normalMatrix;uniform vec3 tint;
out vec3 vNormal;out vec3 vColor;out vec3 vWorld;out vec2 vUv;out vec3 vMaterial;
void main(){vec4 world=model*vec4(position,1.0);vWorld=world.xyz;vNormal=normalize(normalMatrix*normal);vColor=color*tint;vUv=uv;vMaterial=material;gl_Position=vp*world;}
)";
    m_simpleShader = qEnvironmentVariableIntValue("FPS_BOARD_SIMPLE_SHADER") != 0;
    m_lowDetail = qEnvironmentVariableIntValue("FPS_BOARD_LOW_DETAIL") != 0;
    m_lowDetailActors =
        m_lowDetail || qEnvironmentVariableIntValue("FPS_BOARD_LOW_DETAIL_ACTORS") != 0;
    m_lowDetailViewmodel =
        m_lowDetail || qEnvironmentVariableIntValue("FPS_BOARD_LOW_DETAIL_VIEWMODEL") != 0;
    m_disableHud = qEnvironmentVariableIntValue("FPS_BOARD_DISABLE_HUD") != 0;
    bool renderScaleOk = false;
    const float requestedRenderScale =
        qEnvironmentVariable("FPS_BOARD_RENDER_SCALE").toFloat(&renderScaleOk);
    m_renderScale = renderScaleOk ? std::clamp(requestedRenderScale, .40f, 1.f) : 1.f;
    QByteArray fragment = prefix;
    if (m_simpleShader) {
        fragment += R"(
in vec3 vNormal;in vec3 vColor;in vec3 vWorld;out vec4 fragColor;
uniform vec3 eye;uniform float glow;uniform float fogEnabled;uniform float opacity;
void main(){
  vec3 N=normalize(vNormal);
  float diffuse=max(dot(N,normalize(vec3(-0.35,0.85,0.45))),0.0);
  vec3 lit=vColor*(0.48+0.52*diffuse);
  lit=mix(lit,vColor*1.20,clamp(glow,0.0,1.0));
  float distanceFog=clamp(length(vWorld-eye)*0.0035,0.0,0.55)*fogEnabled;
  fragColor=vec4(mix(lit,vec3(0.12,0.19,0.25),distanceFog),opacity);
}
)";
    } else {
        fragment += R"(
in vec3 vNormal;in vec3 vColor;in vec3 vWorld;in vec2 vUv;in vec3 vMaterial;out vec4 fragColor;
uniform vec3 eye;uniform float glow;uniform float fogEnabled;uniform float opacity;uniform vec2 arenaSize;
uniform sampler2D weaponBase;uniform sampler2D weaponNormal;uniform sampler2D weaponOrm;
vec3 weaponLighting(){
  bool textured=vMaterial.z>0.5;
  vec3 base=textured?pow(texture(weaponBase,vUv).rgb,vec3(2.2))*vColor:pow(vColor,vec3(2.2));
  vec3 orm=textured?texture(weaponOrm,vUv).rgb:vec3(1.0,vMaterial.y,vMaterial.x);
  float rough=clamp(orm.g,0.18,1.0),metal=clamp(orm.b,0.0,1.0);
  vec3 N=normalize(vNormal),dp1=dFdx(vWorld),dp2=dFdy(vWorld);
  vec2 duv1=dFdx(vUv),duv2=dFdy(vUv);
  float det=duv1.x*duv2.y-duv1.y*duv2.x;
  if(textured && abs(det)>0.00000001){
    vec3 T=(dp1*duv2.y-dp2*duv1.y)/det;
    T=T-N*dot(N,T);
    if(dot(T,T)>0.0000000001){
      T=normalize(T);
      vec3 B=normalize(cross(N,T))*sign(det);
      vec3 sampled=texture(weaponNormal,vUv).xyz*2.0-1.0;
      N=normalize(mat3(T,B,N)*sampled);
    }
  }
  vec3 V=normalize(eye-vWorld),L=normalize(vec3(-0.35,0.85,0.45)),H=normalize(V+L);
  float NoL=max(dot(N,L),0.0),NoV=max(dot(N,V),0.001),NoH=max(dot(N,H),0.0),VoH=max(dot(V,H),0.0);
  float a=rough*rough,a2=a*a,d=NoH*NoH*(a2-1.0)+1.0;
  float D=a2/(3.14159265*d*d+0.0001),k=(rough+1.0)*(rough+1.0)/8.0;
  float G=NoL/(NoL*(1.0-k)+k)*NoV/(NoV*(1.0-k)+k);
  vec3 F0=mix(vec3(0.04),base,metal),F=F0+(1.0-F0)*pow(1.0-VoH,5.0);
  vec3 spec=D*G*F/max(4.0*NoL*NoV,0.001);
  vec3 diffuse=(1.0-F)*(1.0-metal)*base/3.14159265;
  // Analytic sky/ground fill: no expensive cubemap or screen-space reflection.
  vec3 sky=mix(vec3(0.20,0.22,0.25),vec3(0.58,0.66,0.76),N.y*0.5+0.5);
  vec3 fill=base*(1.0-metal)*sky*0.65+F0*sky*(0.30+0.15*(1.0-rough));
  vec3 linear=(diffuse+spec)*NoL*2.8+fill*mix(0.4,1.0,orm.r);
  return pow(linear/(linear+vec3(0.65)),vec3(1.0/2.2));
}
void main(){float light=0.42+0.58*max(dot(normalize(vNormal),normalize(vec3(-0.35,0.85,0.45))),0.0);
vec2 cell=vWorld.xz*0.5;vec2 footprint=max(fwidth(cell),vec2(0.0001));
vec3 surface=vColor;
if(fogEnabled>0.5 && abs(vWorld.y)<0.0005 && vNormal.y>0.99 && all(lessThan(abs(vWorld.xz),arenaSize*0.5))){
vec2 edge=abs(fract(cell+0.5)-0.5);
vec2 lines=1.0-smoothstep(vec2(0.0),footprint,edge);
float fade=1.0-smoothstep(0.12,0.45,max(footprint.x,footprint.y));
surface=mix(surface,vec3(0.46,0.50,0.48),max(lines.x,lines.y)*fade*0.7);}
vec3 lit=vMaterial.z>0.1?mix(weaponLighting(),surface*1.3,glow):surface*mix(light,1.3,glow);
float fog=(1.0-exp(-length(vWorld-eye)*0.006))*fogEnabled;
fragColor=vec4(mix(lit,vec3(0.12,0.19,0.25),clamp(fog,0.0,0.7)),opacity);}
)";
    }
    if (!m_program.addShaderFromSourceCode(QOpenGLShader::Vertex, vertex) ||
        !m_program.addShaderFromSourceCode(QOpenGLShader::Fragment, fragment) || !m_program.link()) {
        m_error = m_program.log();
        return;
    }
    if (!m_buffer.create() || !m_vao.create()) {
        m_error = QStringLiteral("无法创建 GPU 缓冲区。请检查 OpenGL 驱动。");
        return;
    }
    for (const auto kind : {WeaponKind::Sniper, WeaponKind::Smg, WeaponKind::Pistol}) {
        const auto &asset = visual::builtinWeapon(kind); // Also initializes static Qt resources.
        if (!asset.ready()) {
            m_error = QStringLiteral("内置枪械资源校验失败：%1").arg(asset.error);
            return;
        }
    }
    if (!visual::builtinMelee().ready()) {
        m_error = QStringLiteral("信条资源校验失败：%1").arg(visual::builtinMelee().error);
        return;
    }
    const char *atlasNames[]{"basecolor", "normal", "orm"};
    for (int i = 0; i < 3; ++i) {
        const QImage image(QString(":/data/weapons/atlas_%1.png").arg(atlasNames[i]));
        if (image.isNull() || image.size() != QSize(2048, 2048)) {
            m_error = QStringLiteral("内置枪械贴图缺失或尺寸不正确。");
            return;
        }
        m_weaponTextures[i] = std::make_unique<QOpenGLTexture>(image.mirrored());
        if (!m_weaponTextures[i]->isCreated() || !m_weaponTextures[i]->isStorageAllocated()) {
            m_error = QStringLiteral("无法分配枪械纹理，请检查 OpenGL 驱动或显存。");
            return;
        }
        m_weaponTextures[i]->setMinificationFilter(QOpenGLTexture::LinearMipMapLinear);
        m_weaponTextures[i]->setMagnificationFilter(QOpenGLTexture::Linear);
        m_weaponTextures[i]->setWrapMode(QOpenGLTexture::ClampToEdge);
    }
    m_ready = true;
    m_characterPath = visual::characterDirectory();
    if (!m_characterPath.isEmpty())
        m_character.initialize(m_characterPath);
    else
        m_character.useBasic();
    refreshCharacterLibrary();
    m_session.setAppearance(m_character.ready() ? m_character.asset().assetId : QString{});
    qInfo().noquote() << "Character:" << m_character.status();
    m_riflePath = visual::rifleDirectory();
    if (!m_riflePath.isEmpty() && !m_rifle.load(m_riflePath))
        m_rifleStatus = m_rifle.error;
    qInfo().noquote() << "Rifle:" << (m_rifle.ready() ? m_rifle.name : QStringLiteral("基础步枪"))
                      << m_rifleStatus;
    rebuild();
}
void GameWidget::rebuild() {
    if (!m_ready)
        return;
    visual::Mesh all;
    m_ranges.clear();
    auto add = [&](const QString &id, const visual::Mesh &mesh) {
        m_ranges[id] = {int(all.size()), int(mesh.size())};
        all.insert(all.end(), mesh.begin(), mesh.end());
    };
    add("scene", visual::scenery(m_session.map()));
    visual::Mesh customRifle = m_rifle.mesh;
    add("soldier", visual::soldier(WeaponKind::Rifle, m_rifle.ready() ? &customRifle : nullptr));
    add("soldierLow", visual::soldierLow());
    add("soldierLower", visual::soldierLower());
    add("creed", visual::builtinMelee().mesh);
    auto meleeWithHands = visual::builtinMelee().mesh;
    visual::append(meleeWithHands, visual::meleeHands(), QMatrix4x4{});
    add("creed_hands", meleeWithHands);
    auto meleeWithGlove = visual::builtinMelee().mesh;
    visual::append(meleeWithGlove, visual::meleeGlove(), QMatrix4x4{});
    add("creed_glove", meleeWithGlove);
    add("guard_hand", visual::meleeGuardHand());
    add("creed_upper", visual::soldierMeleeUpper());
    add("soldierUpper",
        visual::soldierUpper(WeaponKind::Rifle, {}, m_rifle.ready() ? &customRifle : nullptr));
    for (std::size_t i = 0; i < WeaponCount; ++i) {
        const auto kind = WeaponKind(i);
        const auto *override = m_rifle.ready() && kind == WeaponKind::Rifle ? &customRifle : nullptr;
        auto withHands = override ? *override : visual::weapon(kind, false);
        visual::append(withHands, visual::weaponHands(kind), QMatrix4x4{});
        add(weaponMesh(kind), withHands);
        add(QStringLiteral("bare_weapon_%1").arg(int(kind)),
            override ? *override : visual::weapon(kind, false));
        add(upperMesh(kind), visual::soldierUpper(kind, {}, override));
    }
    if (m_rifle.ready()) {
        for (const auto &part : m_rifle.parts)
            add("rifle_" + part.name, visual::Mesh(m_rifle.mesh.begin() + part.first,
                                                   m_rifle.mesh.begin() + part.first + part.count));
        add("rifle_hands", visual::weaponHands(WeaponKind::Rifle));
    }
    add("cylinder", visual::cylinder());
    add("cube", visual::cube());
    add("sphere", visual::sphere());
    add("hemisphere", visual::hemisphere());
    add("throwable_0", visual::throwable(SkillEffect::Smoke));
    add("throwable_1", visual::throwable(SkillEffect::Explosion));
    add("held_0", visual::heldThrowable(SkillEffect::Smoke));
    add("held_1", visual::heldThrowable(SkillEffect::Explosion));
    add("held_armed", visual::heldThrowable(SkillEffect::Explosion, true));
    add("upper_held_0", visual::soldierUpper(WeaponKind::Rifle, SkillEffect::Smoke));
    add("upper_held_1", visual::soldierUpper(WeaponKind::Rifle, SkillEffect::Explosion));
    m_vao.bind();
    m_buffer.bind();
    m_buffer.setUsagePattern(QOpenGLBuffer::StaticDraw);
    m_buffer.allocate(all.data(), int(all.size() * sizeof(visual::Vertex)));
    m_program.bind();
    glEnableVertexAttribArray(0);
    glVertexAttribPointer(0, 3, GL_FLOAT, GL_FALSE, sizeof(visual::Vertex),
                          reinterpret_cast<void *>(offsetof(visual::Vertex, position)));
    glEnableVertexAttribArray(1);
    glVertexAttribPointer(1, 3, GL_FLOAT, GL_FALSE, sizeof(visual::Vertex),
                          reinterpret_cast<void *>(offsetof(visual::Vertex, normal)));
    glEnableVertexAttribArray(2);
    glVertexAttribPointer(2, 3, GL_FLOAT, GL_FALSE, sizeof(visual::Vertex),
                          reinterpret_cast<void *>(offsetof(visual::Vertex, color)));
    glEnableVertexAttribArray(3);
    glVertexAttribPointer(3, 2, GL_FLOAT, GL_FALSE, sizeof(visual::Vertex),
                          reinterpret_cast<void *>(offsetof(visual::Vertex, uv)));
    glEnableVertexAttribArray(4);
    glVertexAttribPointer(4, 3, GL_FLOAT, GL_FALSE, sizeof(visual::Vertex),
                          reinterpret_cast<void *>(offsetof(visual::Vertex, surface)));
    m_vao.release();
    m_buffer.release();
    m_program.release();
    m_mapRevision = m_session.mapRevision();
}
void GameWidget::resizeGL(int, int) {
    layoutButtons();
}
void GameWidget::layoutButtons() {
    const int w = 112, gap = 8, right = 16;
    const int start = width() - right - (w * 4 + gap * 3);
    int i = 0;
    for (auto *b : {m_start, m_pause, m_readyButton, m_settings})
        if (b)
            b->setGeometry(start + (w + gap) * i++, width() < 960 ? 42 : 18,
                           w, m_touchEnabled ? 44 : 36);
    layoutTouchControls();
}
void GameWidget::draw(const QString &mesh, const QMatrix4x4 &model, QVector3D tint, float glow,
                      float opacity) {
    const auto range = m_ranges.at(mesh);
    if (m_benchmarkActive) {
        ++m_benchmarkDrawCalls;
        m_benchmarkVertices += quint64(range.count);
    }
    m_program.setUniformValue("model", model);
    m_program.setUniformValue("normalMatrix", model.normalMatrix());
    m_program.setUniformValue("tint", tint);
    m_program.setUniformValue("glow", glow);
    m_program.setUniformValue("opacity", opacity);
    for (unsigned i = 0; i < m_weaponTextures.size(); ++i)
        if (m_weaponTextures[i])
            m_weaponTextures[i]->bind(i);
    m_program.setUniformValue("weaponBase", 0);
    m_program.setUniformValue("weaponNormal", 1);
    m_program.setUniformValue("weaponOrm", 2);
    glDrawArrays(GL_TRIANGLES, range.first, range.count);
}
void GameWidget::drawCharacter(const QString &pose, const QMatrix4x4 &model, const QMatrix4x4 &vp, float lean,
                               bool viewmodel) {
    m_character.draw(pose, model, vp, qv(m_eye), lean, viewmodel);
    // The character has its own VAO, shader and texture bindings.
    m_vao.bind();
    m_program.bind();
}
void GameWidget::toggleCharacterPreview() {
    setCharacterPreview(!m_characterPreview);
}
void GameWidget::setCharacterPreviewMotion(int motion) {
    m_previewMotion = std::clamp(motion, 0, 8);
}
void GameWidget::setCharacterPreview(bool active) {
    release();
    m_characterPreview = active;
    m_previewLocomotion.reset();
    m_previewPosition = {};
    m_previewJump = 0;
    update();
}
void GameWidget::paintGL() {
    QElapsedTimer benchmarkPaint;
    if (m_benchmarkActive) {
        benchmarkPaint.start();
        const qint64 paintNs = m_benchmarkWall.nsecsElapsed();
        if (m_benchmarkLastPaintNs > 0)
            m_benchmarkFrameIntervalMs.push_back((paintNs - m_benchmarkLastPaintNs) / 1000000.0);
        m_benchmarkLastPaintNs = paintNs;
    }
    const qreal pixelRatio = devicePixelRatioF();
    const QSize outputSize(std::max(1, int(width() * pixelRatio)),
                           std::max(1, int(height() * pixelRatio)));
    const QSize sceneSize(std::max(1, int(outputSize.width() * m_renderScale)),
                          std::max(1, int(outputSize.height() * m_renderScale)));
    if (m_renderScale < .999f) {
        if (!m_sceneFramebuffer || m_sceneFramebuffer->size() != sceneSize) {
            QOpenGLFramebufferObjectFormat framebufferFormat;
            framebufferFormat.setAttachment(QOpenGLFramebufferObject::Depth);
            framebufferFormat.setTextureTarget(GL_TEXTURE_2D);
            m_sceneFramebuffer =
                std::make_unique<QOpenGLFramebufferObject>(sceneSize, framebufferFormat);
        }
        m_sceneFramebuffer->bind();
        glViewport(0, 0, sceneSize.width(), sceneSize.height());
    }
    glClearColor(.12f, .19f, .25f, 1);
    glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);
    if (m_ready) {
        if (m_mapRevision != m_session.mapRevision())
            rebuild();
        const auto *local = m_session.local();
        Player camera;
        if (local)
            camera = *local;
        else
            camera.position = {0, 0, 18};
        camera.yaw = m_yaw;
        m_cameraLean = constrainedLean(m_session.map(), camera.position, m_yaw, camera.lean);
        camera.lean = m_cameraLean;
        m_eye = eyePosition(m_session.map(), camera);
        m_projection.setToIdentity();
        m_projection.perspective(float(viewFov()), float(width()) / std::max(1, height()), .06f, 400.f);
        m_view.setToIdentity();
        const auto forward = qv(direction(m_yaw, m_pitch));
        const auto right = qv(rightDirection(m_yaw));
        const auto up = QVector3D::crossProduct(right, forward).normalized();
        const double roll = m_cameraLean * LeanAngle * Pi / 180;
        m_view.lookAt(qv(m_eye), qv(m_eye) + forward,
                      up * float(std::cos(roll)) + right * float(std::sin(roll)));
        if (m_characterPreview) {
            m_eye = direction(camera.yaw + m_characterOrbit, 0) * 3.2 + Vec3{0, 1.12, 0};
            m_projection.setToIdentity();
            m_projection.perspective(55, float(width()) / std::max(1, height()), .06f, 400.f);
            m_view.setToIdentity();
            m_view.lookAt(qv(m_eye), {0, .80f, 0}, {0, 1, 0});
        }
        m_vao.bind();
        m_program.bind();
        glEnable(GL_DEPTH_TEST);
        glEnable(GL_CULL_FACE);
        glCullFace(GL_BACK);
        m_program.setUniformValue("vp", m_projection * m_view);
        m_program.setUniformValue("eye", qv(m_eye));
        m_program.setUniformValue("arenaSize",
                                  QVector2D(float(session().map().width), float(session().map().depth)));
        m_program.setUniformValue("fogEnabled", 1.f);
        if (m_characterPreview)
            draw("cube", visual::transform({0, -.06f, 0}, {12, .12f, 12}), {.27f, .36f, .40f});
        else
            draw("scene", QMatrix4x4{});
        for (const auto &t : m_session.view().targets) {
            if (m_characterPreview)
                continue;
            if (t.hp <= 0) {
                draw("cube", visual::transform(qv(t.position) + QVector3D{0, .06f, 0}, {.6f, .08f, .6f}),
                     {.9f, .35f, .1f});
                continue;
            }
            auto targetModel = visual::transform(qv(t.position));
            targetModel.rotate(180, 0, 1, 0);
            if (m_lowDetailActors) {
                draw("soldierLow", targetModel, {1.2f, .92f, .62f});
            } else if (m_character.ready()) {
                drawCharacter("world_rifle", targetModel, m_projection * m_view);
                const auto &binding = m_character.pose("world_rifle");
                drawWeapon(WeaponKind::Rifle,
                           targetModel * visual::transform(binding.gunOrigin,
                                                           QVector3D(binding.gunScale, binding.gunScale,
                                                                     binding.gunScale)));
            } else
                draw("soldier", targetModel, {1.2f, .92f, .62f});
        }
        for (auto it = m_remoteCharacters.begin(); it != m_remoteCharacters.end();) {
            const bool active = std::any_of(
                m_session.view().players.begin(), m_session.view().players.end(), [&](const auto &entry) {
                    return QString::fromStdString(entry.second.appearance) == it->first;
                });
            if (!active) {
                it->second->destroy();
                it = m_remoteCharacters.erase(it);
            } else
                ++it;
        }
        std::map<Id, Player> previewPlayers;
        if (m_characterPreview) {
            Player shown = local ? *local : Player{};
            shown.id = m_session.playerId();
            shown.position = {};
            if (m_previewJump > 0)
                shown.position.y = std::sin((.8f - m_previewJump) / .8f * Pi) * 1.1;
            shown.hp = 100;
            shown.yaw = m_yaw;
            shown.weapon = m_selectedWeapon; // Showcase loadout works even while the real room is ready.
            shown.melee = m_melee;
            shown.meleeEntryLift = 0; // Preview owns its own continuous three-cut showcase clock.
            if (m_melee) {
                double cycle = 0;
                for (int i = 0; i < 3; ++i)
                    cycle += meleeDuration(i);
                double t = std::fmod(m_meleePreviewTime, cycle + .65);
                shown.meleeAttacking = t < cycle;
                shown.meleeSerial = shown.meleeAttacking ? 1 : 0;
                shown.meleeStage = 0;
                while (shown.meleeStage < 2 && t >= meleeDuration(shown.meleeStage))
                    t -= meleeDuration(shown.meleeStage++);
                shown.meleeTime = t;
                shown.meleeEntryLift = shown.meleeAttacking && shown.meleeStage == 2 ? 1 : 0;
            }
            previewPlayers.emplace(shown.id, std::move(shown));
        }
        const auto &displayPlayers = m_characterPreview ? previewPlayers : m_session.view().players;
        for (const auto &[id, p] : displayPlayers)
            if (m_characterPreview ? id == m_session.playerId() : id != m_session.playerId()) {
                if (p.hp <= 0) {
                    draw("cube", visual::transform(qv(p.position) + QVector3D{0, .06f, 0}, {.7f, .10f, .7f}),
                         {.8f, .2f, .2f});
                    continue;
                }
                QMatrix4x4 model;
                model.translate(qv(p.position));
                model.rotate(float(-p.yaw), 0, 1, 0);
                const double lean = constrainedLean(m_session.map(), p.position, p.yaw, p.lean);
                const auto *held = findSkill(m_session.skills(), p.heldSkill);
                auto *character = id == m_session.playerId()
                                      ? (m_character.ready() ? &m_character : nullptr)
                                      : remoteCharacter(QString::fromStdString(p.appearance));
                const bool blade = p.melee && !held;
                if (blade && character &&
                    (!character->asset().poses.count("world_creed") ||
                     !character->pose("world_creed").hasReverseGripCalibration))
                    character = nullptr; // Preserve old gun skins; an uncalibrated knife uses base arms.
                const auto gesture = visual::creedGesture(
                    p.meleeStage, p.meleeTime,
                    blade && (p.meleeAttacking ||
                              (p.meleeStage == 1 && p.meleeSerial != 0 &&
                               p.meleeTime >= meleeDuration(1))) &&
                        (m_characterPreview || m_session.view().phase == Phase::Running),
                    p.meleeEntryLift);
                if (character) {
                    const auto pose =
                        blade ? QStringLiteral("world_creed")
                              : "world_" + visual::characterPose(
                                               p.weapon,
                                               held ? (held->effect == SkillEffect::Smoke ? "smoke" : "frag")
                                                    : QString{},
                                               p.primed);
                    const auto &binding = character->pose(pose);
                    const auto &gait =
                        m_characterPreview ? m_previewLocomotion.state() : m_locomotion[id].state();
                    auto handPivot = binding.rightWrist;
                    if (blade) {
                        const auto guard = visual::meleeWorldGuardBase(
                            binding.rig, visual::locomotionPalette(binding.rig, gait, binding.gunOrigin));
                        handPivot = guard[17].map(binding.rig.bind[17]);
                    }
                    const auto action =
                        visual::meleeHandMotion(gesture, handPivot, false);
                    character->draw(pose, model, m_projection * m_view, qv(m_eye), float(lean), false, &gait,
                                    blade ? &action : nullptr, gesture.chestYaw, blade ? &gesture : nullptr);
                    m_vao.bind();
                    m_program.bind();
                    const auto upper = model * visual::upperBodyPose(lean) *
                                       (blade ? character->meleeWeaponPose(pose, gait, action, gesture)
                                              : character->weaponPose(pose, gait));
                    if (held)
                        draw(QStringLiteral("throwable_%1").arg(int(held->effect)),
                             upper * visual::transform(binding.rightWrist + QVector3D(0, 0, -.045f),
                                                       {.75f, .75f, .75f}));
                    else if (blade)
                        draw("creed",
                             upper * visual::transform(binding.gunOrigin, {binding.gunScale, binding.gunScale,
                                                                           binding.gunScale}));
                    else
                        drawWeapon(p.weapon, upper * visual::transform(binding.gunOrigin,
                                                                       {binding.gunScale, binding.gunScale,
                                                                        binding.gunScale}));
                } else {
                    if (blade) {
                        const auto upper = model * visual::upperBodyPose(lean);
                        const auto rig = visual::basicMeleeRig();
                        const auto rest = visual::transform({.2f, 1.30f, -.38f}, {.52f, .52f, .52f});
                        const auto &gait =
                            m_characterPreview ? m_previewLocomotion.state() : m_locomotion[id].state();
                        const auto guard = visual::meleeWorldGuardBase(
                            rig, visual::locomotionPalette(rig, gait, {.2f, 1.30f, -.38f}));
                        const auto action = visual::meleeHandMotion(gesture, guard[17].map(rig.bind[17]), false);
                        const auto palette = visual::meleeUpperPalette(
                            rig, guard, action, gesture);
                        draw("creed_upper", upper * palette[13], {.65f, 1.15f, 1.25f});
                        draw("cube", model * palette[1] * visual::transform({0, .82f, 0}, {.49f, .24f, .32f}),
                             {.065f, .085f, .10f});
                        for (int hip : {2, 6}) {
                            const auto a = palette[hip].map(rig.bind[hip]);
                            const auto b = palette[hip + 1].map(rig.bind[hip + 1]);
                            const auto c = palette[hip + 2].map(rig.bind[hip + 2]);
                            draw("cylinder", model * visual::segment(a, b, .115f), {.19f, .25f, .28f});
                            draw("cylinder", model * visual::segment(b, c, .105f), {.19f, .25f, .28f});
                            draw("cube",
                                 model * palette[hip + 2] *
                                     visual::transform(rig.bind[hip + 2] + QVector3D(0, -.06f, -.07f),
                                                       {.24f, .20f, .37f}),
                                 {.065f, .085f, .10f});
                        }
                        const auto shoulder = palette[15].map(rig.bind[15]);
                        const auto elbow = palette[16].map(rig.bind[16]);
                        const auto wrist = palette[17].map(rig.bind[17]);
                        draw("cylinder", upper * visual::segment(shoulder, elbow, .075f), {.19f, .25f, .28f});
                        draw("cylinder", upper * visual::segment(elbow, wrist, .063f), {.19f, .25f, .28f});
                        draw("sphere", upper * visual::transform(elbow, {.13f, .13f, .13f}),
                             {.19f, .25f, .28f});
                        draw("creed_glove", upper * palette[17] * rest);
                        const auto leftShoulder = palette[18].map(rig.bind[18]);
                        const auto leftElbow = palette[19].map(rig.bind[19]);
                        const auto leftWrist = palette[20].map(rig.bind[20]);
                        draw("cylinder", upper * visual::segment(leftShoulder, leftElbow, .075f),
                             {.19f, .25f, .28f});
                        draw("cylinder", upper * visual::segment(leftElbow, leftWrist, .063f),
                             {.19f, .25f, .28f});
                        draw("sphere", upper * visual::transform(leftElbow, {.13f, .13f, .13f}),
                             {.19f, .25f, .28f});
                        draw("guard_hand", upper * palette[20] * visual::transform(rig.bind[20]));
                    } else {
                        draw("soldierLower", model, {.65f, 1.15f, 1.25f});
                        draw(held ? QStringLiteral("upper_held_%1").arg(int(held->effect))
                                  : upperMesh(p.weapon),
                             model * visual::upperBodyPose(lean), {.65f, 1.15f, 1.25f});
                    }
                }
            }
        drawThrowPreview();
        for (const auto &t : m_session.view().traces) {
            const double progress=visual::traceProgress(t);
            const auto span=t.to-t.from;
            if (m_characterPreview || progress<0 || progress>=1 || span.length()<=.01) continue;
            const auto head=t.from+span*(.10+.90*progress);
            const auto tail=head-unit(span)*std::min(.28,span.length()*.09);
            draw("cylinder",visual::segment(qv(tail),qv(head),.025f),{1.f,.75f,.28f},1);
        }
        for (const auto &p : m_session.view().throwables)
            if (const auto *s = findSkill(m_session.skills(), p.skill); s && !m_characterPreview) {
                auto model = visual::transform(qv(p.position));
                if (!p.resting)
                    model.rotate(float(p.fuse * 240), 1, 0, 1);
                draw(QStringLiteral("throwable_%1").arg(int(s->effect)), model);
            }
        // Two-sided opaque shell: outside AND inside views cannot see through the smoke.
        // Depth testing still allows an intervening wall to occlude the dome naturally.
        glDisable(GL_CULL_FACE);
        m_program.setUniformValue("fogEnabled", 0.f);
        for (const auto &field : m_session.view().fields)
            if (!m_characterPreview && field.effect == SkillEffect::Smoke && field.life > 0) {
                const float radius = float(fieldRadius(field));
                draw("hemisphere", visual::transform(qv(field.position), {radius, radius, radius}),
                     {.94f, .96f, .97f}, .45f);
            }
        glEnable(GL_BLEND);
        glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
        glDepthMask(GL_FALSE);
        for (const auto &field : m_session.view().fields)
            if (!m_characterPreview && field.effect == SkillEffect::Explosion && field.life > 0) {
                const float radius = float(fieldRadius(field));
                draw("sphere", visual::transform(qv(field.position), {radius, radius, radius}),
                     {1.f, .43f, .08f}, .8f, float(.30 * field.life / field.duration));
            }
        glDepthMask(GL_TRUE);
        glDisable(GL_BLEND);
        glEnable(GL_CULL_FACE);
        if (local && local->hp > 0 && !m_characterPreview) {
            float lower = 0;
            for (const auto &b : m_session.map().walls)
                if (auto d = rayBox(m_eye, direction(m_yaw, m_pitch), b, 1.2))
                    lower = std::max(lower, float(1.2 - *d));
            QMatrix4x4 weaponProjection;
            weaponProjection.perspective(64, float(width()) / std::max(1, height()), .015f, 10.f);
            glClear(GL_DEPTH_BUFFER_BIT);
            m_program.setUniformValue("vp", weaponProjection);
            m_program.setUniformValue("eye", QVector3D{});
            m_program.setUniformValue("fogEnabled", 0.f);
            if (m_lowDetailViewmodel) {
                draw("cube", visual::transform({.32f, -.25f, -.72f}, {.10f, .10f, .48f}),
                     {.20f, .26f, .29f});
            } else {
            const auto &magazine = local->magazines[std::size_t(m_selectedWeapon)];
            const auto *held = findSkill(m_session.skills(), local->heldSkill);
            const float aim = held ? 0.f : m_aim.amount();
            const float steady = 1.f - .84f * visual::aimWeight(aim);
            QMatrix4x4 sightFrame;
            sightFrame.translate(m_selectedWeapon == WeaponKind::Rifle && m_rifle.ready()
                                     ? m_rifle.sight
                                     : visual::weaponSight(m_selectedWeapon));
            const auto hip = visual::transform({.29f, -.25f, -.48f}, {.8f, .8f, .8f});
            QMatrix4x4 motion;
            // The real pistol has a lower bore/grip relation than the old box.
            // Raise the WHOLE viewmodel so its slide and hands are visible; do
            // not distort the mesh, move a wrist alone or change the aim ray.
            if (m_selectedWeapon == WeaponKind::Pistol && !held && !m_melee)
                motion.translate(0, .13f, 0);
            motion.translate(0, -lower * .22f, lower * .12f + float(m_recoil * .03));
            motion.rotate(float(-m_cameraLean * 5 * steady), 0, 0, 1);
            motion.rotate(float(m_recoil * 3 * (.35f + .65f * steady)), 1, 0, 0);
            if (magazine.reloadRemaining > 0 && !held && !m_melee) {
                const float progress =
                    float(1 - magazine.reloadRemaining / weaponSpec(m_selectedWeapon).reloadSeconds);
                const float amount = std::sin(std::clamp(progress, 0.f, 1.f) * float(Pi));
                motion.translate(0, -.28f * amount, .12f * amount);
                motion.rotate(-30 * amount, 0, 0, 1);
            }
            auto gun =
                visual::aimDownSightPose(hip, sightFrame, aim, visual::aimEyeRelief(m_selectedWeapon)) *
                motion * hip;
            if (m_melee && !held) {
                const bool skinned = m_character.ready() && m_character.asset().poses.count("fp_creed") &&
                                     m_character.pose("fp_creed").hasReverseGripCalibration;
                const auto gesture = visual::framedMeleeGesture(
                    visual::creedGesture(local->meleeStage, local->meleeTime,
                                         local->melee &&
                                             (local->meleeAttacking ||
                                              (local->meleeStage == 1 && local->meleeSerial != 0 &&
                                               local->meleeTime >= meleeDuration(1))) &&
                                             controlsActive() && !m_menu &&
                                             m_session.online() && m_session.view().phase == Phase::Running,
                                         local->meleeEntryLift));
                if (skinned) {
                    const auto &binding = m_character.pose("fp_creed");
                    const auto neutral =
                        visual::meleeViewmodelBase(binding.rig, {}, binding.gunOrigin, binding.gunScale);
                    const auto action =
                        visual::meleeHandMotion(gesture, binding.rig.coordinated && binding.rig.enabled
                                                             ? neutral[17].map(binding.rig.bind[17])
                                                             : binding.rightWrist);
                    auto arms = visual::transform(visual::meleeViewmodelOrigin() - binding.gunOrigin) *
                                motion *
                                visual::viewmodelLocomotion(m_locomotion[m_session.playerId()].state());
                    QMatrix4x4 weaponAction;
                    if (binding.rig.coordinated && binding.rig.enabled) {
                        // A shoulder-elbow-wrist chain bends the skinned arm.
                        // Do not swing the entire arm mesh around its wrist.
                        m_character.draw("fp_creed", arms, weaponProjection, {}, 0, true, nullptr, &action,
                                         gesture.chestYaw, &gesture);
                        m_vao.bind();
                        m_program.bind();
                        weaponAction = m_character.meleeWeaponPose("fp_creed", {}, action, gesture);
                    } else {
                        // Preserve old private packs; the new articulated mesh is opt-in.
                        drawCharacter("fp_creed", arms * action, weaponProjection, 0, true);
                        weaponAction = action;
                    }
                    draw("creed",
                         arms * weaponAction *
                             visual::transform(binding.gunOrigin,
                                               {binding.gunScale, binding.gunScale, binding.gunScale}));
                } else {
                    const auto rig = visual::basicMeleeRig(true);
                    const auto rest = visual::transform(visual::meleeViewmodelOrigin(), {.63f, .63f, .63f});
                    const auto neutral =
                        visual::meleeViewmodelBase(rig, {}, visual::meleeViewmodelOrigin(), .63f);
                    const auto action = visual::meleeHandMotion(gesture, neutral[17].map(rig.bind[17]));
                    const auto palette = visual::meleeUpperPalette(rig, neutral, action, gesture);
                    const auto shoulder = palette[15].map(rig.bind[15]);
                    const auto elbow = palette[16].map(rig.bind[16]);
                    const auto wrist = palette[17].map(rig.bind[17]);
                    const auto frame =
                        motion * visual::viewmodelLocomotion(m_locomotion[m_session.playerId()].state());
                    draw("cylinder", frame * visual::segment(shoulder, elbow, .052f), {.18f, .25f, .27f});
                    draw("sphere", frame * visual::transform(elbow, {.095f, .095f, .095f}),
                         {.18f, .25f, .27f});
                    draw("cylinder", frame * visual::segment(elbow, wrist, .043f), {.09f, .12f, .13f});
                    draw("creed_glove", frame * palette[17] * rest);
                    const auto leftShoulder = palette[18].map(rig.bind[18]);
                    const auto leftElbow = palette[19].map(rig.bind[19]);
                    const auto leftWrist = palette[20].map(rig.bind[20]);
                    draw("cylinder", frame * visual::segment(leftShoulder, leftElbow, .052f),
                         {.18f, .25f, .27f});
                    draw("sphere", frame * visual::transform(leftElbow, {.095f, .095f, .095f}),
                         {.18f, .25f, .27f});
                    draw("cylinder", frame * visual::segment(leftElbow, leftWrist, .043f),
                         {.09f, .12f, .13f});
                    draw("guard_hand", frame * palette[20] * visual::transform(rig.bind[20]));
                }
            } else if (m_character.ready()) {
                const auto pose =
                    "fp_" + visual::characterPose(
                                m_selectedWeapon,
                                held ? (held->effect == SkillEffect::Smoke ? "smoke" : "frag") : QString{},
                                local->primed);
                const auto &binding = m_character.pose(pose);
                if (m_character.asset().locomotion.coordinated) {
                    auto gait = m_locomotion[m_session.playerId()].state();
                    gait.weight *= steady;
                    motion *= visual::viewmodelLocomotion(gait);
                }
                const auto boundGun = visual::transform(
                    binding.gunOrigin, {binding.gunScale, binding.gunScale, binding.gunScale});
                // Arms and gun share one correction: no floating support palm
                // while shouldering, regardless of the character's arm length.
                motion = visual::aimDownSightPose(boundGun, sightFrame, aim,
                                                  visual::aimEyeRelief(m_selectedWeapon)) *
                         motion;
                drawCharacter(pose, motion, weaponProjection, 0, true);
                if (held)
                    draw(QStringLiteral("throwable_%1").arg(int(held->effect)),
                         motion * visual::transform(binding.rightWrist + QVector3D(0, 0, -.045f)));
                else {
                    gun = motion * boundGun;
                    const float reload =
                        magazine.reloadRemaining > 0
                            ? float(1 - magazine.reloadRemaining / weaponSpec(m_selectedWeapon).reloadSeconds)
                            : 0;
                    drawWeapon(m_selectedWeapon, gun, false, reload, float(m_recoil));
                }
            } else if (held) {
                auto hand = visual::transform({.28f, -.24f, -.70f}, {1.15f, 1.15f, 1.15f});
                hand.rotate(float(-m_cameraLean * 5), 0, 0, 1);
                draw(local->primed ? QStringLiteral("held_armed")
                                   : QStringLiteral("held_%1").arg(int(held->effect)),
                     hand);
            } else {
                const float reload =
                    magazine.reloadRemaining > 0
                        ? float(1 - magazine.reloadRemaining / weaponSpec(m_selectedWeapon).reloadSeconds)
                        : 0;
                drawWeapon(m_selectedWeapon, gun, true, reload, float(m_recoil));
            }
            if (!m_melee && !held && m_recoil > .5)
                draw("cube",
                     gun * visual::transform(m_selectedWeapon == WeaponKind::Rifle && m_rifle.ready()
                                                 ? m_rifle.muzzle
                                                 : visual::weaponMuzzle(m_selectedWeapon),
                                             {.06f, .06f, .10f}),
                     {1.f, .72f, .23f}, 1);
            }
        }
        m_vao.release();
        m_program.release();
        glDisable(GL_CULL_FACE);
        glDisable(GL_DEPTH_TEST);
    }
    // Qt's OpenGL paint engine assumes texture unit zero on entry. Leaving the
    // PBR atlas on units 0/1/2 makes its radial-gradient shader sample our weapon
    // artwork, turning the ADS vignette into opaque concentric texture rings.
    for (int unit = 2; unit >= 0; --unit) {
        glActiveTexture(GL_TEXTURE0 + unit);
        glBindTexture(GL_TEXTURE_2D, 0);
    }
    if (m_sceneFramebuffer) {
        glBindFramebuffer(GL_READ_FRAMEBUFFER, m_sceneFramebuffer->handle());
        glBindFramebuffer(GL_DRAW_FRAMEBUFFER, defaultFramebufferObject());
        context()->extraFunctions()->glBlitFramebuffer(
            0, 0, sceneSize.width(), sceneSize.height(), 0, 0,
            outputSize.width(), outputSize.height(), GL_COLOR_BUFFER_BIT, GL_LINEAR);
        glBindFramebuffer(GL_FRAMEBUFFER, defaultFramebufferObject());
        glViewport(0, 0, outputSize.width(), outputSize.height());
    }
    if (m_disableHud) {
        if (m_benchmarkActive)
            m_benchmarkPaintMs.push_back(benchmarkPaint.nsecsElapsed() / 1000000.0);
        ++m_frames;
        return;
    }
    QPainter painter(this);
    painter.setRenderHint(QPainter::Antialiasing);
    for (const auto &field : m_session.view().fields)
        if (field.effect == SkillEffect::Smoke && field.life > 0 && m_eye.y >= field.position.y &&
            (m_eye - field.position).length() < fieldRadius(field)) {
            painter.fillRect(rect(), QColor(239, 244, 246, 220));
            break;
        }
    hud(painter);
    throwableHud(painter);
    paintTouchControls(painter);
    painter.end();
    if (m_benchmarkActive)
        m_benchmarkPaintMs.push_back(benchmarkPaint.nsecsElapsed() / 1000000.0);
    ++m_frames;
}
QPointF GameWidget::project(Vec3 position) const {
    const auto clip = m_projection * m_view * QVector4D(qv(position), 1);
    if (clip.w() <= .01)
        return {-10000, -10000};
    const auto p = clip.toVector3DAffine();
    return {(p.x() + 1) * width() / 2, (1 - p.y()) * height() / 2};
}
bool GameWidget::visible(Vec3 p) const {
    if (m_characterPreview)
        return false; // The model inspector is not a third-person enemy observer.
    const auto delta = p - m_eye;
    const auto distance = delta.length();
    if (distance <= .01)
        return true;
    for (const auto &b : m_session.map().walls)
        if (auto d = rayBox(m_eye, unit(delta), b, distance); d && *d < distance - .05)
            return false;
    if (smokeOccludes(m_session.view().fields, m_eye, p))
        return false;
    const auto point = project(p);
    return rect().contains(point.toPoint());
}
void GameWidget::hud(QPainter &p) {
    visual::paintDamageOverlay(p, QRectF(0, 88, width(), std::max(0, height() - 138)),
                               m_damageFeedback.strength());
    const float aim = m_characterPreview ? 0.f : m_aim.amount();
    const bool scoped = aim > .60f;
    const float sightOpacity = visual::aimOverlayOpacity(aim);
    const QPoint center = rect().center();
    if (sightOpacity > .001f) {
        // An open sighting view, not an opaque circular texture that instantly
        // deletes the weapon. The raised arms, rear sight and front post remain
        // visible throughout the full transition.
        p.save();
        p.setOpacity(sightOpacity);
        QRadialGradient vignette(QPointF(center), std::max(width(), height()) * .66);
        vignette.setColorAt(.25, QColor(4, 10, 16, 0));
        vignette.setColorAt(1, QColor(4, 10, 16, 95));
        p.fillRect(rect(), vignette);
        p.setPen(QPen(QColor(193, 224, 223, 210), 1.));
        for (int sign : {-1, 1}) {
            p.drawLine(center + QPoint(sign * 7, 0), center + QPoint(sign * 15, 0));
            p.drawLine(center + QPoint(0, sign * 7), center + QPoint(0, sign * 15));
        }
        p.drawText(
            QRect(center.x() - 145, height() - 104, 290, 22), Qt::AlignCenter,
            QStringLiteral("%1× 瞄准辅助 · 右键放下").arg(weaponSpec(m_selectedWeapon).zoom, 0, 'f', 1));
        p.restore();
    }
    p.fillRect(QRect(0, 0, width(), 88), QColor(9, 20, 30, 235));
    p.fillRect(QRect(0, height() - 50, width(), 50), QColor(9, 20, 30, 235));
    p.setPen(QColor("#e7f2f3"));
    p.setFont(QFont("Sans Serif", 16, QFont::Bold));
    p.drawText(20, 30, QStringLiteral("边界竞技场 / FPS 3D"));
    p.setFont(QFont("Sans Serif", 9));
    p.setPen(QColor("#9ab3bd"));
    p.drawText(
        20, 51,
        QStringLiteral("v0.26.8 · %1")
            .arg(m_session.endpoint().startsWith(':') ? QStringLiteral("未连接") : m_session.endpoint()));
    p.drawText(20, 72, width() < 960 ? phaseName(m_session.view().phase)
                                  : (m_mouseMessage.isEmpty() ? m_session.status() : m_mouseMessage).left(110));
    const int sec = int(std::ceil(m_session.view().remaining));
    p.setFont(QFont("Sans Serif", 17, QFont::Bold));
    p.setPen(QColor("#85e0d0"));
    const int clockX = width() < 960 ? width() - 85 : std::max(340, width() - 590);
    p.drawText(QRect(clockX - 70, 13, 140, 30), Qt::AlignCenter,
               QStringLiteral("%1:%2").arg(sec / 60, 2, 10, QChar('0')).arg(sec % 60, 2, 10, QChar('0')));
    p.setFont(QFont("Sans Serif", 9));
    if (width() >= 960)
        p.drawText(QRect(clockX - 90, 46, 180, 24), Qt::AlignCenter, phaseName(m_session.view().phase));
    p.setPen(QColor("#cee3e7"));
    p.drawText(
        20, height() - 29,
        p.fontMetrics().elidedText(
            m_touchEnabled ? QStringLiteral("左侧摇杆移动 · 空白处滑动转向 · 攻击键可拖动瞄准 · 设置切换输入") : QStringLiteral(
                                             "1/2/4/5 换枪 · 3 信条 · 左键三连击 · R 换弹 · Q/E 探头 · 空格跳跃 · Esc/F10 释放 · F1 设置"),
            Qt::ElideRight, width() - 410));
    p.setPen(QColor("#8ea8b5"));
    p.drawText(20, height() - 10,
               QStringLiteral("%1 FPS · RTT %2 ms · 全状态练习模式 · 枪械互伤 / 手雷含自伤")
                   .arg(m_fps, 0, 'f', 0)
                   .arg(m_session.rtt(), 0, 'f', 0));
    if (const auto *local = m_session.local()) {
        const auto &spec = weaponSpec(m_selectedWeapon);
        const auto &magazine = local->magazines[std::size_t(m_selectedWeapon)];
        p.setPen(QColor("#f4c878"));
        p.drawText(QRect(width() - 370, height() - 43, 350, 24), Qt::AlignRight,
                   m_melee ? QStringLiteral("信条 · 指虎刺击 / 斜斩 / 强力横斩")
                           : QStringLiteral("%1  %2 / %3  ·  备弹 ∞")
                                 .arg(QString::fromUtf8(spec.name))
                                 .arg(magazine.ammo)
                                 .arg(spec.capacity));
        p.setPen(QColor("#9ab7bf"));
        p.drawText(QRect(width() - 370, height() - 23, 350, 20), Qt::AlignRight,
                   !m_melee && magazine.reloadRemaining > 0
                       ? QStringLiteral("换弹中 %1 秒 · 击败 %2")
                             .arg(magazine.reloadRemaining, 0, 'f', 1)
                             .arg(local->kills)
                       : QStringLiteral("发射 %1 · 命中 %2 · 爆头 %3 · 击败 %4")
                             .arg(local->shots)
                             .arg(local->hits)
                             .arg(local->headshots)
                             .arg(local->kills));
        if (!m_melee && magazine.reloadRemaining > 0) {
            const QRectF bar(width() / 2. - 100, height() - 92, 200, 7);
            p.fillRect(bar, QColor("#172c39"));
            p.fillRect(QRectF(bar.x(), bar.y(),
                              bar.width() * (1 - magazine.reloadRemaining / spec.reloadSeconds),
                              bar.height()),
                       QColor("#84dec8"));
        }
        p.setPen(QColor("#9ab7bf"));
        p.drawText(20, 108,
                   QStringLiteral("[%1] %2  ·  %3 · 高度 %4 m%5")
                       .arg(m_melee ? MeleeSlot : weaponSlot(m_selectedWeapon))
                       .arg(m_melee ? QStringLiteral("信条") : QString::fromUtf8(spec.name))
                       .arg(m_cameraLean < -.02  ? QStringLiteral("左探头")
                            : m_cameraLean > .02 ? QStringLiteral("右探头")
                                                 : QStringLiteral("正立"))
                       .arg(local->position.y, 0, 'f', 2)
                       .arg((local->melee != m_melee || (!m_melee && local->weapon != m_selectedWeapon)) &&
                                    m_session.view().phase == Phase::Running
                                ? QStringLiteral(" · 切换中")
                                : QString{}));
        if (m_hitText > 0)
            p.drawText(QRect(width() / 2 - 150, height() / 2 + 42, 300, 25), Qt::AlignCenter,
                       QStringLiteral("%1 · %2 伤害")
                           .arg(local->lastHitPart == HitPart::None
                                    ? QStringLiteral("近战 / 爆炸")
                                    : QString::fromUtf8(hitPartName(local->lastHitPart)))
                           .arg(local->lastDamage, 0, 'f', 0));
        for (std::size_t i = 0; !m_touchEnabled && i < SkillSlotCount; ++i) {
            const auto *s = findSkill(m_session.skills(), local->skills[i]);
            const auto it = local->skillCooldowns.find(local->skills[i]);
            const double cd = it == local->skillCooldowns.end() ? 0 : it->second;
            const QRectF card(20 + i * 168, height() - 109, 160, 48);
            p.setPen(QColor(cd > .01 ? "#466170" : "#78b7ac"));
            p.setBrush(QColor(10, 27, 38, 235));
            p.drawRoundedRect(card, 6, 6);
            p.drawText(card.adjusted(10, 3, -4, -23), Qt::AlignLeft | Qt::AlignVCenter,
                       QStringLiteral("[%1] %2")
                           .arg(QChar(SkillKeys[i]))
                           .arg(s ? QString::fromStdString(s->name) : QStringLiteral("未配置")));
            p.setPen(QColor("#a4c2cc"));
            p.drawText(card.adjusted(10, 23, -4, -3), Qt::AlignLeft | Qt::AlignVCenter,
                       !s         ? QStringLiteral("F1 → 技能配置")
                       : cd > .01 ? QStringLiteral("冷却 %1 秒").arg(cd, 0, 'f', 1)
                                  : QStringLiteral("就绪 · 按键拿在手上"));
        }
        p.setPen(QColor("#e5c37d"));
        if (!m_touchEnabled)
            p.drawText(20, height() - 118, QStringLiteral("金币 %1　·　F1 配置 V / G 技能").arg(local->coins));
        p.setPen(QColor("#a6d9e3"));
        p.drawText(20, 131,
                   QStringLiteral("房间 %1/%4 人 · 地图 %2×%3m · 随机出生 / 3 秒复活")
                       .arg(m_session.view().players.size())
                       .arg(m_session.map().width, 0, 'f', 0)
                       .arg(m_session.map().depth, 0, 'f', 0)
                       .arg(m_session.capacity()));
        for (const auto &[id, other] : m_session.view().players) {
            if (id == local->id || other.hp <= 0 || scoped || !visible(eyePosition(m_session.map(), other)))
                continue;
            const auto at = project(other.position + Vec3{0, 2.1, 0});
            if (at.y() < 145 || at.y() > height() - 130)
                continue;
            const QRectF bar(at.x() - 35, at.y(), 70, 5);
            p.fillRect(bar, QColor(20, 30, 35, 220));
            p.fillRect(QRectF(bar.x(), bar.y(), bar.width() * other.hp / 100, 5), QColor("#ef8874"));
            p.setPen(QColor("#ffd0bd"));
            p.drawText(
                QRectF(at.x() - 100, at.y() - 21, 200, 19), Qt::AlignCenter,
                QStringLiteral("%1 · %2HP").arg(QString::fromStdString(other.name)).arg(other.hp, 0, 'f', 0));
        }
        for (const auto &t : m_session.view().targets)
            if (!scoped && visible(t.position + Vec3{0, 1.8, 0})) {
                const auto at = project(t.position + Vec3{0, 2.2, 0});
                if (at.y() < 105 || at.y() > height() - 65)
                    continue;
                QRectF bar(at.x() - 30, at.y(), 60, 5);
                p.fillRect(bar, QColor(20, 30, 35, 200));
                p.fillRect(QRectF(bar.x(), bar.y(), bar.width() * t.hp / 100, 5), QColor("#f2be63"));
                p.setPen(QColor("#f6d18a"));
                p.drawText(QRectF(at.x() - 65, at.y() - 20, 130, 18), Qt::AlignCenter,
                           t.hp > 0 ? QStringLiteral("训练目标 %1").arg(t.id)
                                    : QStringLiteral("%1 秒后复活").arg(t.respawn, 0, 'f', 1));
            }
    }
    p.setPen(QPen(QColor(232, 249, 244, int(255 * (1.f - visual::aimWeight(aim)))), 1.4));
    if (aim < .999f && !m_characterPreview)
        for (int sign : {-1, 1}) {
            p.drawLine(center + QPoint(sign * 5, 0), center + QPoint(sign * 12, 0));
            p.drawLine(center + QPoint(0, sign * 5), center + QPoint(0, sign * 12));
        }
    if (m_hitFlash > 0) {
        p.setPen(QPen(QColor(255, 204, 100, int(255 * m_hitFlash)), 2));
        for (int x : {-1, 1})
            for (int y : {-1, 1})
                p.drawLine(center + QPoint(x * 15, y * 15), center + QPoint(x * 22, y * 22));
    }
    const bool dead = m_session.local() && m_session.local()->hp <= 0;
    if (!m_characterPreview && !dead &&
        (!controlsActive() || !m_session.online() || m_session.view().phase != Phase::Running)) {
        const QRectF panel(width() / 2. - 240, height() / 2. - 65, 480, 130);
        p.setPen(QPen(QColor("#4f7684")));
        p.setBrush(QColor(9, 24, 35, 225));
        p.drawRoundedRect(panel, 12, 12);
        p.setPen(QColor("#e5f1ef"));
        p.setFont(QFont("Sans Serif", 16, QFont::Bold));
        const QString title = !m_session.online() ? QStringLiteral("连接训练服务器")
                              : m_session.view().phase == Phase::Running
                                  ? (m_touchEnabled ? QStringLiteral("触摸摇杆或滑动场景，开始控制")
                                                    : QStringLiteral("点击场景，进入第一人称控制"))
                                  : phaseName(m_session.view().phase);
        p.drawText(panel.adjusted(15, 15, -15, -65), Qt::AlignCenter, title);
        p.setFont(QFont("Sans Serif", 10));
        p.setPen(QColor("#a6c3cb"));
        p.drawText(
            panel.adjusted(15, 60, -15, -15), Qt::AlignCenter,
            m_session.online()
                ? (m_mouse.pending() ? QStringLiteral("正在启动相对鼠标捕获；Alt 可取消，请稍候")
                   : m_calibrationRequested
                       ? QStringLiteral("点击场景，向一侧按习惯拉动一次鼠标，再按 Alt 完成校准")
                       : m_touchEnabled ? QStringLiteral("左手摇杆移动，右手滑动瞄准\n屏幕按键支持切刀、切枪、探头和技能") : QStringLiteral(
                             "右上角开始 / 继续训练，Esc 或 F10 释放鼠标\n设置中可校准一次拉动转 90°"))
                : QStringLiteral("右上角填写服务器地址；默认端口 45455\n可使用 --local 先体验本机联机练习"));
    }
    if (m_characterPreview) {
        const QRectF banner(width() / 2. - 280, height() - 175, 560, 55);
        p.fillRect(banner, QColor(7, 24, 32, 225));
        p.setPen(QColor("#bcefe2"));
        p.setFont(QFont("Sans Serif", 11, QFont::Bold));
        p.drawText(banner, Qt::AlignCenter,
                   QStringLiteral("角色展示 · %1 · 拖动旋转\nWASD 原地预览跑步 / 空格预览跳跃 · F2 返回")
                       .arg(m_character.ready() ? m_character.asset().name : QStringLiteral("基础人物")));
    }
    if (m_captured && m_calibrating) {
        p.setPen(QColor("#ffe19d"));
        p.drawText(QRect(20, 100, width() - 40, 36), Qt::AlignCenter,
                   QStringLiteral("90°校准：向一侧拉动一次，然后按 Alt 完成。本次不转动、不射击。"));
    }
    if (!m_ready) {
        p.fillRect(rect(), QColor(8, 15, 23, 235));
        p.setPen(Qt::white);
        p.drawText(rect().adjusted(35, 90, -35, -60), Qt::AlignCenter | Qt::TextWordWrap,
                   QStringLiteral(
                       "3D 图形初始化失败\n%1\n请检查 OpenGL 3.3 / 驱动；普通 Qt 2D 窗口成功不代表 3D 可用。")
                       .arg(m_error));
    }
}
void GameWidget::tick() {
    QElapsedTimer benchmarkTick;
    if (m_benchmarkActive)
        benchmarkTick.start();
    const double elapsed = m_clock.restart() / 1000.0;
    const double dt = std::min(.1, elapsed);
    if (dt <= 0)
        return;
    consumeTouchInput();
    Command input;
    input.yaw = m_yaw;
    input.pitch = m_pitch;
    input.weapon = m_selectedWeapon;
    input.melee = m_melee;
    if (controlsActive() && !m_calibrating && !m_menu && m_session.online()) {
        const auto remote = m_remoteInput.movementKeys();
        const auto native = remote.available ? remote : m_mouse.nativeMovementKeys();
        const bool forward = native.available ? native.forward
                                              : m_keys.contains(Qt::Key_W) || m_keys.contains(Qt::Key_Up);
        const bool backward = native.available ? native.backward
                                               : m_keys.contains(Qt::Key_S) || m_keys.contains(Qt::Key_Down);
        const bool left = native.available ? native.left
                                           : m_keys.contains(Qt::Key_A) || m_keys.contains(Qt::Key_Left);
        const bool right = native.available ? native.right
                                            : m_keys.contains(Qt::Key_D) || m_keys.contains(Qt::Key_Right);
        input.forward = int(forward) - int(backward);
        input.strafe = int(right) - int(left);
        if (m_touchDriving) {
            const auto movement = m_touch.movement();
            // The server normalizes diagonal motion too; analog direction has unit speed.
            input.forward += -movement.y();
            input.strafe += movement.x();
        }
        const double movementLength = std::hypot(input.forward, input.strafe);
        if (movementLength > 1.) {
            input.forward /= movementLength;
            input.strafe /= movementLength;
        }
        // A quick tap may begin and end between render ticks. Preserve one
        // simulation fire pulse as well as the throwable's press/release edges.
        input.fire = m_fire || m_primaryPressed || (m_touchDriving && m_touch.held(TouchAction::Fire));
        input.jump = m_jumpRequested || (native.available ? native.jump : m_keys.contains(Qt::Key_Space));
        input.lean = native.available ? int(native.leanRight) - int(native.leanLeft)
                                      : int(m_keys.contains(Qt::Key_E)) - int(m_keys.contains(Qt::Key_Q));
        if (m_touchDriving)
            input.lean = std::clamp(input.lean + int(m_touch.held(TouchAction::LeanRight)) -
                                       int(m_touch.held(TouchAction::LeanLeft)), -1., 1.);
        input.reload = !m_melee && m_reloadRequested;
        input.scoped = !m_melee && m_scoped;
        input.skills = m_skillRequested;
        input.primaryPressed = m_primaryPressed;
        input.primaryReleased = m_primaryReleased;
        input.cancelSkill = m_cancelSkillRequested;
    }
    m_session.advance(dt, input);
    for (auto it = m_locomotion.begin(); it != m_locomotion.end();)
        if (!m_session.view().players.count(it->first))
            it = m_locomotion.erase(it);
        else
            ++it;
    if (m_session.view().phase != Phase::Paused)
        for (const auto &[id, player] : m_session.view().players)
            // Animation measures displayed displacement over wall time. Using
            // the simulation's .1s catch-up cap here mislabels an ordinary slow
            // render frame as a teleport and repeatedly resets a remote gait.
            m_locomotion[id].update(qv(player.position), float(player.yaw), player.grounded, player.hp > 0,
                                    player.spawnSerial, float(std::min(.25, elapsed)),
                                    m_session.view().phase == Phase::Running, float(player.verticalVelocity),
                                    float(player.jumpLoad));
    if (m_characterPreview) {
        m_meleePreviewTime += dt;
        static const QVector3D motions[]{{0, 0, 0},   {0, 0, -1}, {0, 0, 1},  {-1, 0, 0}, {1, 0, 0},
                                         {-1, 0, -1}, {1, 0, -1}, {-1, 0, 1}, {1, 0, 1}};
        auto movement = motions[m_previewMotion];
        QVector3D keys{float(m_keys.contains(Qt::Key_D)) - float(m_keys.contains(Qt::Key_A)), 0,
                       float(m_keys.contains(Qt::Key_S)) - float(m_keys.contains(Qt::Key_W))};
        if (!keys.isNull())
            movement = keys;
        m_previewPosition += movement.normalized() * float(4.8 * dt);
        m_previewJump = std::max(0.f, m_previewJump - float(dt));
        m_previewLocomotion.update(m_previewPosition, 0, m_previewJump <= 0, true, 1, float(dt), true);
    }
    m_damageFeedback.update(m_session.local(), m_session.view().phase, m_session.online(), elapsed);
    m_jumpRequested = false;
    m_reloadRequested = false;
    m_skillRequested = {};
    m_primaryPressed = m_primaryReleased = m_cancelSkillRequested = false;
    const auto phase = m_session.view().phase;
    const bool phaseChanged = phase != m_phase;
    if (phaseChanged) {
        m_phase = phase;
        m_lastHits = m_lastShots = 0;
        m_hitText = m_hitFlash = m_recoil = 0;
        if (phase != Phase::Running)
            release();
        else if (m_captureWhenRunning) {
            m_captureWhenRunning = false;
            const auto ticket = m_captureTicket;
            QTimer::singleShot(0, this, [this, ticket] {
                if (ticket == m_captureTicket)
                    capture();
            });
        }
    }
    if (!m_session.online() && (controlsActive() || m_mouse.pending()))
        release();
    m_recoil = std::max(0.0, m_recoil - dt * 12);
    m_hitFlash = std::max(0.0, m_hitFlash - dt * 5);
    m_hitText = std::max(0., m_hitText - dt);
    if (const auto *p = m_session.local()) {
        if (p->hp <= 0 && (controlsActive() || m_mouse.pending()))
            release();
        if (!p->heldSkill.empty())
            m_scoped = false;
        if (p->shots > m_lastShots)
            m_recoil = 1;
        if (p->hits > m_lastHits) {
            m_hitFlash = 1;
            m_hitText = .9;
        }
        if (p->magazines[std::size_t(m_selectedWeapon)].reloadRemaining > 0)
            m_scoped = false;
        m_lastShots = p->shots;
        m_lastHits = p->hits;
    }
    const auto *aimPlayer = m_session.local();
    if (!m_session.online() || !aimPlayer || aimPlayer->hp <= 0 || m_characterPreview)
        m_aim.reset();
    else
        m_aim.update(scopeActive(), m_selectedWeapon, dt);
    m_fpsTime += dt;
    if (m_fpsTime >= .5) {
        m_fps = m_frames / m_fpsTime;
        m_fpsTime = 0;
        m_frames = 0;
    }
    const bool online = m_session.online();
    if (phaseChanged || online != m_lastUiOnline) {
        m_start->setEnabled(online && (phase == Phase::Ready || phase == Phase::Finished));
        m_pause->setEnabled(online && (phase == Phase::Running || phase == Phase::Paused));
        m_pause->setText(phase == Phase::Paused ? QStringLiteral("继续") : QStringLiteral("暂停"));
        m_readyButton->setEnabled(online && phase != Phase::Ready);
        m_lastUiOnline = online;
    }
    update();
    if (m_benchmarkActive)
        m_benchmarkTickMs.push_back(benchmarkTick.nsecsElapsed() / 1000000.0);
}
void GameWidget::capture() {
    if (m_characterPreview)
        return;
    if (!m_ready || !m_session.online() || m_session.view().phase != Phase::Running || !m_session.local() ||
        m_session.local()->hp <= 0)
        return;
    if (m_mouse.pending() || m_captured)
        return;
    m_touch.reset();
    m_touchDriving = false;
    m_fire = false;
    m_mouseMessage.clear();
    setFocus();
    m_calibrating = m_calibrationRequested;
    m_calibrationRequested = false;
    m_calibrationX = 0;
    setCursor(Qt::BlankCursor);
    m_mouse.capture(quintptr(winId()), m_windowToken);
    if (!m_captured && !m_mouse.pending())
        unsetCursor();
}
void GameWidget::release(bool finishCalibration) {
    if (m_calibrating && finishCalibration) {
        const double count = std::abs(m_calibrationX);
        if (count >= 90. / MaxSensitivity && count <= 90. / MinSensitivity) {
            setSensitivity(90. / count);
            m_mouseMessage =
                QStringLiteral("90°校准完成：%1 度/计数。点击场景继续。").arg(m_sensitivity, 0, 'f', 4);
        } else
            m_mouseMessage = QStringLiteral("校准未生效：请向同一方向拉动更明显的一段距离后再按 Alt。");
    }
    m_calibrating = m_calibrationRequested = m_captureOnRelease = false;
    m_qtMouseHaveLast = m_qtMouseWarpPending = false;
    ++m_captureTicket;
    m_captured = false;
    m_touchDriving = false;
    m_touch.reset();
    for (const auto &[id, button] : m_touchUiButtons) {
        (void)id;
        button->setDown(false);
    }
    m_touchUiButtons.clear();
    m_fire = false;
    m_jumpRequested = false;
    m_reloadRequested = m_scoped = m_rightDown = false;
    m_skillRequested = {};
    m_primaryPressed = m_primaryReleased = m_cancelSkillRequested = false;
    m_keys.clear();
    m_remoteInput.release();
    m_mouse.release();
    unsetCursor();
    m_session.stop();
}
void GameWidget::applyMouseDelta(QPointF delta) {
    if ((!m_captured && !m_remoteInput.captured()) || m_menu)
        return;
    if (!std::isfinite(delta.x()) || !std::isfinite(delta.y()))
        return;
    if (m_calibrating) {
        m_calibrationX += delta.x();
        return;
    }
    const double zoom = 1. + (weaponSpec(m_selectedWeapon).zoom - 1.) * m_aim.weight();
    const double sensitivity = m_sensitivity / zoom;
    m_yaw = std::remainder(m_yaw + delta.x() * sensitivity, 360.);
    m_pitch = std::clamp(m_pitch - delta.y() * sensitivity * m_mouseVerticalScale, -85., 85.);
}
void GameWidget::selectWeapon(WeaponKind kind) {
    const auto *p = m_session.local();
    if (p && p->primed) {
        m_mouseMessage = QStringLiteral("手雷已经拉环：松开左键投出，切枪不能取消引信。");
        return;
    }
    if (!validWeapon(int(kind)))
        return;
    if (p && !p->heldSkill.empty())
        m_cancelSkillRequested = true;
    m_selectedWeapon = kind;
    m_melee = false;
    m_scoped = m_fire = m_reloadRequested = false;
    m_aim.reset();
    update();
}
void GameWidget::selectMelee() {
    const auto *p = m_session.local();
    if (p && p->primed) {
        m_mouseMessage = QStringLiteral("手雷已经拉环：松开左键投出，切刀不能取消引信。");
        return;
    }
    if (p && !p->heldSkill.empty())
        m_cancelSkillRequested = true;
    m_melee = true;
    m_scoped = m_fire = m_reloadRequested = false;
    m_recoil = 0;
    m_aim.reset();
    update();
}
void GameWidget::toggleScope() {
    if(!supportsAim(m_selectedWeapon)){m_scoped=false;return;}
    const auto *player = m_session.local();
    if (m_melee || !controlsActive() || m_menu || m_calibrating || !m_session.online() ||
        m_session.view().phase != Phase::Running || !player || weaponSpec(m_selectedWeapon).zoom <= 1 ||
        !player->heldSkill.empty() || player->hp <= 0 ||
        player->magazines[std::size_t(m_selectedWeapon)].reloadRemaining > 0)
        return;
    m_scoped = !m_scoped;
}
bool GameWidget::scopeActive() const {
    const auto *player = m_session.local();
    return supportsAim(m_selectedWeapon) && !m_melee && controlsActive() && !m_menu && !m_calibrating && m_scoped && m_session.online() &&
           m_session.view().phase == Phase::Running && weaponSpec(m_selectedWeapon).zoom > 1 && player &&
           player->weapon == m_selectedWeapon && player->heldSkill.empty() && player->hp > 0 &&
           player->magazines[std::size_t(m_selectedWeapon)].reloadRemaining <= 0;
}
double GameWidget::viewFov() const {
    return visual::aimedFov(m_fov, weaponSpec(m_selectedWeapon).zoom,
                            m_characterPreview ? 0.f : m_aim.amount());
}
void GameWidget::togglePause() {
    release();
    m_session.request(m_session.view().phase == Phase::Paused ? "resume" : "pause");
}
void GameWidget::keyPressEvent(QKeyEvent *e) {
    if (e->isAutoRepeat()) {
        e->accept();
        return;
    }
    if (m_characterPreview && e->key() == Qt::Key_Space) {
        if (m_previewJump <= 0)
            m_previewJump = .8f;
        e->accept();
        return;
    }
    if (e->key() == Qt::Key_G || e->key() == Qt::Key_V) {
        if (controlsActive() && !m_menu && !m_calibrating && m_session.view().phase == Phase::Running) {
            for (std::size_t i = 0; i < SkillSlotCount; ++i)
                if (e->key() == int(SkillKeys[i]))
                    m_skillRequested[i] = true;
            m_scoped = false;
        }
        e->accept();
        return;
    }
    if (e->key() >= Qt::Key_1 && e->key() <= Qt::Key_5) {
        if (!m_menu && !m_calibrating) {
            const int slot = e->key() - Qt::Key_0;
            if (slot == MeleeSlot)
                selectMelee();
            else if (const auto kind = slotWeapon(slot))
                selectWeapon(*kind);
        }
    } else if (e->key() == Qt::Key_R) {
        if (!m_melee && controlsActive() && !m_menu && !m_calibrating && m_session.view().phase == Phase::Running) {
            m_reloadRequested = true;
            m_scoped = false;
        }
    } else if (e->key() == Qt::Key_Alt || e->key() == Qt::Key_AltGr) {
        release(true);
    } else if (e->key() == Qt::Key_Escape || e->key() == Qt::Key_F10) {
        // A VNC viewer may consume modifier events and leave the widget flag
        // out of sync with the X11 grab. First Esc always releases every
        // layer; a second Esc opens settings. F10 is release-only.
        const bool held = controlsActive() || m_mouse.pending() || m_mouse.ownsNativeGrab();
        release();
        if (!held && e->key() == Qt::Key_Escape)
            settings();
    } else if (e->key() == Qt::Key_F2) {
        toggleCharacterPreview();
    } else if (e->key() == Qt::Key_F1)
        settings();
    else if (e->key() == Qt::Key_P)
        togglePause();
    else if (e->key() == Qt::Key_Space) {
        if (controlsActive() && !m_menu && !m_calibrating && m_session.view().phase == Phase::Running) {
            m_jumpRequested = true;
            m_keys.insert(Qt::Key_Space);
        }
    } else if (e->key() == Qt::Key_Q || e->key() == Qt::Key_E) {
        if (controlsActive() && !m_menu && !m_calibrating && m_session.view().phase == Phase::Running)
            m_keys.insert(e->key());
    } else if (e->key() == Qt::Key_Return) {
        release();
        m_session.request("start");
    } else
        m_keys.insert(e->key());
    e->accept();
}
void GameWidget::keyReleaseEvent(QKeyEvent *e) {
    if (!e->isAutoRepeat())
        m_keys.remove(e->key());
    e->accept();
}
void GameWidget::mousePressEvent(QMouseEvent *e) {
    if (m_mouse.usesQtEvents() && m_captured && !m_characterPreview) {
        if (e->button() == Qt::LeftButton) {
            if (!m_fire)
                m_primaryPressed = true;
            m_fire = true;
        } else if (e->button() == Qt::RightButton) {
            if (!m_rightDown)
                toggleScope();
            m_rightDown = true;
        }
        e->accept();
        return;
    }
    if (e->source() != Qt::MouseEventNotSynthesized && !m_mouse.configuredForVnc()) {
        e->accept();
        return;
    }
    if (m_characterPreview) {
        m_characterDrag = e->position();
        e->accept();
        return;
    }
    if (e->button() == Qt::LeftButton) {
        if (!m_captured)
            m_captureOnRelease = true;
    }
    e->accept();
}
void GameWidget::mouseReleaseEvent(QMouseEvent *e) {
    if (m_mouse.usesQtEvents() && m_captured && !m_characterPreview) {
        if (e->button() == Qt::LeftButton) {
            if (m_fire)
                m_primaryReleased = true;
            m_fire = false;
        } else if (e->button() == Qt::RightButton) {
            m_rightDown = false;
        }
        e->accept();
        return;
    }
    if (e->source() != Qt::MouseEventNotSynthesized && !m_mouse.configuredForVnc()) {
        e->accept();
        return;
    }
    if (m_characterPreview) {
        e->accept();
        return;
    }
    if (e->button() == Qt::LeftButton) {
        if (!m_captured)
            m_fire = false;
        if (m_captureOnRelease) {
            m_captureOnRelease = false;
            // The initial click's native implicit grab must end before XGrabPointer.
            const auto ticket = m_captureTicket;
            QTimer::singleShot(0, this, [this, ticket] {
                if (ticket == m_captureTicket)
                    capture();
            });
        }
    }
    e->accept();
}
void GameWidget::mouseMoveEvent(QMouseEvent *e) {
    if (m_mouse.usesQtEvents() && m_captured && !m_characterPreview && !m_menu) {
        const QPointF current = e->position();
        const QPointF center(width() * .5, height() * .5);
        if (m_qtMouseWarpPending) {
            // Xvnc normally reports the server-side warp as a synthetic move.
            // Consume that acknowledgement. If it was coalesced with real
            // motion, fall through and measure the real offset from center.
            const QPointF fromCenter = current - center;
            if (std::abs(fromCenter.x()) <= 2.0 && std::abs(fromCenter.y()) <= 2.0) {
                m_qtMouseWarpPending = false;
                m_qtMouseLast = center;
                m_qtMouseHaveLast = true;
                e->accept();
                return;
            }
            m_qtMouseWarpPending = false;
        }
        if (!m_qtMouseHaveLast) {
            // The first event is an absolute VNC position, not motion.
            m_qtMouseLast = current;
            m_qtMouseHaveLast = true;
        } else {
            const QPointF delta = current - m_qtMouseLast;
            m_qtMouseLast = current;
            // Focus and viewport changes can synthesize one large position
            // jump. Dropping it prevents pitch from snapping to +/-85 degrees.
            const double limitX = std::max(120.0, width() * .20);
            const double limitY = std::max(90.0, height() * .20);
            if (std::isfinite(delta.x()) && std::isfinite(delta.y()) &&
                std::abs(delta.x()) <= limitX && std::abs(delta.y()) <= limitY)
                applyMouseDelta(delta);
        }
        // Relative motion over an absolute VNC pointer: return the server
        // pointer to the center after every sample so repeated same-direction
        // mouse strokes never run into the virtual screen edge.
        m_qtMouseLast = center;
        m_qtMouseHaveLast = m_qtMouseWarpPending = true;
        QCursor::setPos(mapToGlobal(center.toPoint()));
        e->accept();
        return;
    }
    if (m_characterPreview && e->buttons().testFlag(Qt::LeftButton)) {
        m_characterOrbit =
            std::remainder(m_characterOrbit + (e->position().x() - m_characterDrag.x()) * .5, 360.);
        m_characterDrag = e->position();
        update();
    }
    // Absolute cursor positions NEVER enter the FPS camera, including warp/edge events.
    e->accept();
}
void GameWidget::focusOutEvent(QFocusEvent *e) {
    release();
    QOpenGLWidget::focusOutEvent(e);
}
bool GameWidget::event(QEvent *e) {
    if (e->type() == QEvent::TouchBegin || e->type() == QEvent::TouchUpdate ||
        e->type() == QEvent::TouchEnd || e->type() == QEvent::TouchCancel)
        return handleTouch(e);
    if (e->type() == QEvent::WindowDeactivate || e->type() == QEvent::Hide)
        release();
    return QOpenGLWidget::event(e);
}
void GameWidget::settings(bool connection) {
    if (m_menu)
        return;
    release();
    m_menu = true;
    QDialog dialog(this);
    dialog.setWindowTitle(QStringLiteral("连接、设置与操作说明"));
    dialog.resize(std::min(720, width() - 20), std::min(580, height() - 20));
    auto *layout = new QVBoxLayout(&dialog);
    auto *tabs = new QTabWidget(&dialog);
    layout->addWidget(tabs);
    auto *page = new QWidget(tabs);
    auto *form = new QFormLayout(page);
    auto *host =
        new QLineEdit(m_session.host().isEmpty() ? QStringLiteral("127.0.0.1") : m_session.host(), page);
    auto *port = new QSpinBox(page);
    port->setRange(1, 65535);
    port->setValue(m_session.port());
    auto *name = new QLineEdit(
        m_session.local() ? QString::fromStdString(m_session.local()->name) : QStringLiteral("玩家"), page);
    name->setMaxLength(24);
    auto *join = new QPushButton(QStringLiteral("连接 / 重新连接"), page);
    auto *weapons = new QComboBox(page);
    weapons->setObjectName("weaponSelection");
    for (std::size_t i = 0; i < WeaponCount; ++i) {
        const auto &spec = weaponSpecs()[i];
        weapons->addItem(QStringLiteral("%1 · %2 · %3 发%4")
                             .arg(weaponSlot(WeaponKind(i)))
                             .arg(QString::fromUtf8(spec.name))
                             .arg(spec.capacity)
                             .arg(spec.zoom > 1 ? QStringLiteral(" · %1× 瞄准镜").arg(spec.zoom, 0, 'f', 1)
                                                : QStringLiteral(" · 无瞄准镜")));
    }
    weapons->addItem(QStringLiteral("3 · 信条 · 指虎刺击 → 斜斩 → 强力横斩"));
    weapons->setCurrentIndex(m_melee ? int(WeaponCount) : int(m_selectedWeapon));
    connect(weapons, qOverload<int>(&QComboBox::currentIndexChanged), &dialog, [this](int index) {
        if (index == int(WeaponCount))
            selectMelee();
        else
            selectWeapon(WeaponKind(index));
    });
    auto *sensitivity = new QDoubleSpinBox(page);
    sensitivity->setObjectName("mouseSensitivity");
    sensitivity->setDecimals(7);
    sensitivity->setRange(MinSensitivity, MaxSensitivity);
    sensitivity->setSingleStep(.0001);
    sensitivity->setSuffix(QStringLiteral(" °/计数"));
    sensitivity->setValue(m_sensitivity);
    sensitivity->setToolTip(QStringLiteral("0.0001～3.0 度/原始计数，默认 0.150；拖动立即生效并保存。"));
    auto *sensitivitySlider = new QSlider(Qt::Horizontal, page);
    sensitivitySlider->setObjectName("mouseSensitivitySlider");
    sensitivitySlider->setRange(0, SensitivitySteps);
    sensitivitySlider->setTracking(true);
    sensitivitySlider->setPageStep(100);
    sensitivitySlider->setValue(sliderFromSensitivity(m_sensitivity));
    auto *sensitivityRow = new QWidget(page);
    auto *sensitivityLayout = new QHBoxLayout(sensitivityRow);
    sensitivityLayout->setContentsMargins(0, 0, 0, 0);
    sensitivityLayout->addWidget(new QLabel(QStringLiteral("慢"), sensitivityRow));
    sensitivityLayout->addWidget(sensitivitySlider, 1);
    sensitivityLayout->addWidget(new QLabel(QStringLiteral("快"), sensitivityRow));
    sensitivityLayout->addWidget(sensitivity);
    connect(sensitivitySlider, &QSlider::valueChanged, &dialog, [this, sensitivity](int step) {
        setSensitivity(sensitivityFromSlider(step));
        const QSignalBlocker blocker(sensitivity);
        sensitivity->setValue(m_sensitivity);
    });
    connect(sensitivity, qOverload<double>(&QDoubleSpinBox::valueChanged), &dialog,
            [this, sensitivitySlider](double value) {
                setSensitivity(value);
                const QSignalBlocker blocker(sensitivitySlider);
                sensitivitySlider->setValue(sliderFromSensitivity(m_sensitivity));
            });
    auto *resetSensitivity = new QPushButton(QStringLiteral("恢复默认灵敏度"), page);
    resetSensitivity->setObjectName("resetMouseSensitivity");
    connect(resetSensitivity, &QPushButton::clicked, &dialog,
            [sensitivity] { sensitivity->setValue(DefaultSensitivity); });
    auto *calibrate = new QPushButton(QStringLiteral("校准：一次拉动转 90°"), page);
    calibrate->setObjectName("calibrateMouse");
    calibrate->setEnabled(m_session.online() && m_session.view().phase == Phase::Running);
    calibrate->setToolTip(QStringLiteral("先开始训练；点击后再点场景，向一侧拉动一次鼠标，按 Alt 完成。"));
    bool calibrationRequested = false;
    connect(calibrate, &QPushButton::clicked, &dialog, [&] {
        calibrationRequested = true;
        dialog.accept();
    });
    auto *fov = new QSpinBox(page);
    fov->setRange(55, 100);
    fov->setValue(int(m_fov));
    form->addRow(QStringLiteral("服务器地址"), host);
    form->addRow(QStringLiteral("端口"), port);
    form->addRow(QStringLiteral("玩家名"), name);
    form->addRow(join);
    form->addRow(QStringLiteral("选择装备"), weapons);
    auto *weaponHelp = new QLabel(QStringLiteral("1狙击、2冲锋、3信条、4手枪、5步枪；刀左键三段循环。\n"
                                                 "枪械右键单击开/关镜、R提前换弹，空匣自动换弹。"
                                                 "各枪独立弹匣、无限备弹；切换不补满弹匣。"),
                                  page);
    weaponHelp->setWordWrap(true);
    form->addRow(weaponHelp);
    form->addRow(QStringLiteral("鼠标灵敏度"), sensitivityRow);
    auto *sensitivityHelp =
        new QLabel(QStringLiteral("范围 0.0001～3.0 °/计数；慢速段更细，拖动立即生效。"), page);
    sensitivityHelp->setWordWrap(true);
    form->addRow(sensitivityHelp);
    form->addRow(resetSensitivity);
    form->addRow(calibrate);
    form->addRow(QStringLiteral("相对输入后端"), new QLabel(m_mouse.backend(), page));
    form->addRow(QStringLiteral("Windows VNC 输入中继"), new QLabel(m_remoteInput.status(), page));
    form->addRow(QStringLiteral("垂直视野角度"), fov);
    auto *limits = new QLabel(QStringLiteral("时限由服务器终端设置：ready → minutes N → "
                                             "start。\n本机客户端没有修改权限。\n全状态练习：手雷伤害含自己 "
                                             "/ 玩家，枪械可互伤；无 DMA 或小地图。"),
                              page);
    limits->setWordWrap(true);
    form->addRow(limits);
    auto *graphics = new QLabel(m_graphics, page);
    graphics->setWordWrap(true);
    graphics->setTextInteractionFlags(Qt::TextSelectableByMouse);
    form->addRow(QStringLiteral("实际图形渲染器"), graphics);
    connect(join, &QPushButton::clicked, &dialog, [&] {
        if (!host->text().trimmed().isEmpty() && !name->text().trimmed().isEmpty()) {
            connectTo(host->text(), quint16(port->value()), name->text());
            dialog.accept();
        }
    });
    auto scrollPage = [tabs](QWidget *content) {
        auto *scroll = new QScrollArea(tabs);
        scroll->setWidgetResizable(true);
        scroll->setWidget(content);
        return scroll;
    };
    tabs->addTab(scrollPage(page), QStringLiteral("连接与设置"));
    tabs->addTab(scrollPage(touchSettings(tabs)), QStringLiteral("触屏控制"));
    tabs->addTab(skillSettings(tabs), QStringLiteral("技能配置"));
    bool showCharacter = false;
    tabs->addTab(characterSettings(dialog, showCharacter), QStringLiteral("角色"));
    tabs->addTab(weaponSettings(dialog), QStringLiteral("枪械外观"));
    auto *manual = new QTextBrowser(tabs);
    QFile file(":/docs/manual.md");
    if (file.open(QIODevice::ReadOnly))
        manual->setMarkdown(QString::fromUtf8(file.readAll()));
    else
        manual->setPlainText(QStringLiteral(
            "WASD移动、Q/E探头、空格跳跃、P暂停；1/2/4/5换枪、3信条、R换弹；V/G技能；Esc/F10释放。"));
    tabs->addTab(manual, QStringLiteral("操作说明"));
    if (!connection)
        tabs->setCurrentWidget(manual);
    auto *buttons = new QDialogButtonBox(QDialogButtonBox::Close, &dialog);
    layout->addWidget(buttons);
    connect(buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::accept);
    dialog.exec();
    setSensitivity(sensitivity->value());
    m_fov = fov->value();
    m_menu = false;
    if (showCharacter)
        m_characterPreview = true;
    m_calibrationRequested = calibrationRequested;
    if (calibrationRequested)
        m_mouseMessage = QStringLiteral("点击场景，向一侧拉动一次鼠标，再按 Alt 完成 90° 校准。");
    setFocus();
    m_clock.restart();
}
} // namespace fps
