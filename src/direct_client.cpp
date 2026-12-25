#include "boardaim.h"
#include <QRandomGenerator>
#include <QPainterPath>
#include <QFontMetricsF>
#include <QOpenGLExtraFunctions>
#include <deque>
#include <QRandomGenerator>
#include <cmath>
#include "relativemouse.h"
#include <QUuid>
#include <future>
#include <chrono>
#include <QFile>
#include <QtEndian>
#include "aimpose.h"
#include "shot_effect.h"
#include "appsettings.h"
#include "character.h"
#include <tuple>
#include "dma_overlay_protocol.h"
#include "equipment.h"
#include "meleeviewmodel.h"
#include "meleepose.h"
#include "foregroundmotion.h"
#include <QFile>
#include "mesh.h"
#include "server.h"
#include "session.h"
#include "remote_render_test.h"
#include "stream_settings_panel.h"
#include "weaponasset.h"
#include <QApplication>
#include <limits>
#include <QCommandLineParser>
#include <QComboBox>
#include <QCursor>
#include <QDialog>
#include <QDialogButtonBox>
#include <QDir>
#include <QDoubleSpinBox>
#include <QElapsedTimer>
#include <QFileInfo>
#include <QFormLayout>
#include <QHBoxLayout>
#include <QKeyEvent>
#include <QLabel>
#include <QLocalSocket>
#include <QMatrix4x4>
#include <QMouseEvent>
#include <QOpenGLBuffer>
#include <QOpenGLFunctions>
#include <QOpenGLFramebufferObject>
#include <QOpenGLContext>
#include <QOffscreenSurface>
#include <QOpenGLPaintDevice>
#include <QOpenGLTexture>
#include <QOpenGLExtraFunctions>
#include <QImage>
#include <QOpenGLShaderProgram>
#include <QOpenGLVertexArrayObject>
#include <QOpenGLWindow>
#include <QPainter>
#include <QPolygonF>
#include <QPushButton>
#include <QSet>
#include <QSignalBlocker>
#include <QSlider>
#include <QSpinBox>
#include <QSurfaceFormat>
#include <QStaticText>
#include <QTabWidget>
#include <QTextBrowser>
#include <QTextStream>
#include <QThread>
#include <QTimer>
#include <QVBoxLayout>
#include <QWidget>
#include <algorithm>
#include <cmath>
#include <cstring>
#include <map>
#include <memory>
#include <vector>

namespace {
bool streamEnabled(){return qEnvironmentVariableIntValue("FPS_REMOTE_RENDER")!=0 || qEnvironmentVariableIntValue("FPS_REMOTE_RENDER_TEST")!=0;}
// The user's calibrated V3.3.9 value is the intentional slowest setting.
// Keeping the exact persisted value makes the slider's left edge reproduce
// the current feel instead of falling into an unusably slow range.
constexpr double MinSensitivity = .005989866431403959;
constexpr double MaxSensitivity = 3.;
constexpr double DefaultSensitivity = .12;
constexpr double DefaultVerticalScale = 2. / 3.;
constexpr int SensitivitySteps = 2000;

double sensitivityFromSlider(int step) {
    step = std::clamp(step, 0, SensitivitySteps);
    return MinSensitivity *
           std::exp(std::log(MaxSensitivity / MinSensitivity) * step / SensitivitySteps);
}

int sliderFromSensitivity(double value) {
    value = std::clamp(value, MinSensitivity, MaxSensitivity);
    return int(std::lround(std::log(value / MinSensitivity) /
                           std::log(MaxSensitivity / MinSensitivity) * SensitivitySteps));
}

QVector3D qv(fps::Vec3 value) {
    return {float(value.x), float(value.y), float(value.z)};
}

QString phaseLabel(fps::Phase phase) {
    switch (phase) {
    case fps::Phase::Ready:
        return QStringLiteral("准备中");
    case fps::Phase::Running:
        return QStringLiteral("训练进行中");
    case fps::Phase::Paused:
        return QStringLiteral("已暂停");
    case fps::Phase::Finished:
        return QStringLiteral("本轮结束");
    }
    return QStringLiteral("未知状态");
}

QString weaponMeshName(fps::WeaponKind kind) {
    return QStringLiteral("weapon_%1").arg(int(kind));
}

QString bareWeaponMeshName(fps::WeaponKind kind) {
    return QStringLiteral("bare_weapon_%1").arg(int(kind));
}

QString characterFillMeshName(fps::WeaponKind kind) {
    return QStringLiteral("character_fill_%1").arg(int(kind));
}


double directAimZoom(fps::WeaponKind kind) {
    switch (kind) {
    case fps::WeaponKind::Sniper:
        return 2.0;
    case fps::WeaponKind::Rifle:
        return 1.5;
    case fps::WeaponKind::Smg:
        return 1.18;
    case fps::WeaponKind::Pistol:
        return 1.12;
    default:
        return 1.0;
    }
}

float directEyeRelief(fps::WeaponKind kind) {
    switch (kind) {
    case fps::WeaponKind::Rifle:
        return .26f;
    case fps::WeaponKind::Smg:
        return .61f;
    case fps::WeaponKind::Pistol:
        // Full ADS renders the calibrated bare gun, so it can sit closer than
        // the old generic-hand model without a sleeve filling the screen.
        return .56f;
    default:
        return fps::visual::aimEyeRelief(kind);
    }
}

QMatrix4x4 directViewmodelStage(fps::WeaponKind kind) {
    QMatrix4x4 stage;
    // Start farther from the camera and enter from the lower-right shoulder.
    // ADS still aligns the sight itself, while the receiver, stock and arms
    // retain the familiar right/below sight picture used by modern FPS games.
    switch (kind) {
    case fps::WeaponKind::Rifle:
        stage.translate(.060f, -.052f, -.16f);
        stage.scale(.94f);
        break;
    case fps::WeaponKind::Smg:
        stage.translate(.070f, -.058f, -.15f);
        stage.scale(.93f);
        break;
    case fps::WeaponKind::Pistol:
        stage.translate(.060f, -.050f, -.14f);
        stage.scale(.94f);
        break;
    default:
        stage.translate(.052f, -.050f, -.15f);
        stage.scale(.94f);
        break;
    }
    return stage;
}

struct Range { int first=0,count=0; };
struct SpatialRange { Range range; QVector3D center,extent; };

class DirectClient final : public QOpenGLWindow, protected QOpenGLFunctions {
  public:
    DirectClient(const QString &host, quint16 port, int benchmarkSeconds)
        : m_benchmarkSeconds(benchmarkSeconds) {
        m_mouseToken = "fps-direct-" + QUuid::createUuid().toString(QUuid::Id128);
        setTitle(QStringLiteral("硅基2027：智械危机 · 本地游戏 [%1]").arg(m_mouseToken));
        m_localMouse.motion = [this](QPointF delta) {
            if (entering() || !m_captured || m_settingsOpen || m_remoteTest) return;
            m_yaw += delta.x() * m_sensitivity;
            m_pitch = std::clamp(m_pitch - delta.y() * m_sensitivity * m_verticalScale, -82., 82.);
            if (++m_localMotionEvents == 1) qInfo("LOCAL_RAW_MOUSE_MOTION yaw=%.3f pitch=%.3f", m_yaw, m_pitch);
        };
        m_localMouse.button = [this](bool down) { if(!entering() && m_captured && !m_settingsOpen) setPrimary(down); };
        m_localMouse.rightButton = [this](bool down) { if(down && !m_localRightDown && m_captured && !m_settingsOpen) alternate(); m_localRightDown=down; };
        m_localMouse.altPressed = [this] { releaseInput(); };
        m_localMouse.captureChanged = [this](bool active) {
            m_captured=active; resetPrimary(); m_localMotionEvents=0;
            if(active) setCursor(QCursor(Qt::BlankCursor));
            else {unsetCursor(); m_keys.clear(); m_localRightDown=false;}
            qInfo().noquote()<<"LOCAL_MOUSE_CAPTURE"<<active<<m_localMouse.backend();
        };
        m_localMouse.failed = [](QString error) { qWarning().noquote()<<"LOCAL_MOUSE_FAILED"<<error; };
        m_duelSlot=qEnvironmentVariableIntValue("FPS_DUEL_SLOT");
        m_dmaAllowed=m_duelSlot!=2 && qEnvironmentVariableIntValue("FPS_DIRECT_DMA_ALLOWED")==1 && qEnvironmentVariable("OSD16_MODE")=="hw" && !qEnvironmentVariableIsEmpty("OSD16_LAB_DIR");
        if(m_duelSlot)m_yaw=m_duelSlot==1?90:-90;
        if(qEnvironmentVariableIntValue("FPS_DIRECT_LONG_MAP"))m_yaw=fps::gateYaw(m_duelSlot==2?1:-1);
        auto settings = fps::appSettings();
        bool sensitivityOk = false;
        const double savedSensitivity =
            settings.value("mouse/rawSensitivity", DefaultSensitivity).toDouble(&sensitivityOk);
        if (sensitivityOk && std::isfinite(savedSensitivity))
            m_sensitivity = std::clamp(savedSensitivity, MinSensitivity, MaxSensitivity);
        bool verticalOk = false;
        const double savedVertical =
            settings.value("mouse/verticalScale", DefaultVerticalScale).toDouble(&verticalOk);
        if (verticalOk && std::isfinite(savedVertical))
            m_verticalScale = std::clamp(savedVertical, .1, 2.);
        m_fov = std::clamp(settings.value("video/fov", 78).toDouble(), 55., 100.);
        bool startWeaponOk = false;
        const int startWeapon = qEnvironmentVariableIntValue("FPS_DIRECT_START_WEAPON", &startWeaponOk);
        if (startWeaponOk && startWeapon >= 0 && startWeapon < int(fps::WeaponKind::Count))
            m_selectedWeapon = fps::WeaponKind(startWeapon);
        if (qEnvironmentVariableIntValue("FPS_DIRECT_START_AIMED") != 0)
            m_aimToggled = true;
        // Keep the selected character model by default. The lightweight hands
        // remain an explicit diagnostic/performance option rather than silently
        // replacing the player's authored first-person appearance.
        m_simpleHands = qEnvironmentVariableIsSet("FPS_DIRECT_SIMPLE_HANDS") &&
                        qEnvironmentVariableIntValue("FPS_DIRECT_SIMPLE_HANDS") != 0;
        if(m_dmaAllowed)m_streamPanel.overlay=settings.value("board/overlay",true).toBool();
        if(m_dmaAllowed)m_streamPanel.mode=std::clamp(settings.value("board/mode",m_streamPanel.mode).toInt(),0,2);
        if(m_dmaAllowed)m_streamPanel.zone=std::clamp(settings.value("board/zone",m_streamPanel.zone).toInt(),0,2);
        if(m_dmaAllowed)m_streamPanel.scope=std::clamp(settings.value("board/scope",m_streamPanel.scope).toInt(),0,2);
        if(m_dmaAllowed)m_streamPanel.smooth=std::clamp(settings.value("board/smooth",m_streamPanel.smooth).toInt(),0,1);
        m_dmaEnabled = m_dmaAllowed && qEnvironmentVariableIntValue("FPS_DIRECT_DMA_DEFAULT") != 0;
        m_benchmarkFire = qEnvironmentVariableIntValue("FPS_DIRECT_BENCH_FIRE") != 0;
        m_benchmarkMove = qEnvironmentVariableIntValue("FPS_DIRECT_BENCH_MOVE") != 0;
        m_districtPreview=qEnvironmentVariableIntValue("FPS_DIRECT_DISTRICT_PREVIEW") != 0;
        if (m_districtPreview) {
            m_yaw=qEnvironmentVariableIntValue("FPS_DIRECT_LONG_MAP")?90:-45;
            m_pitch=qEnvironmentVariableIntValue("FPS_DIRECT_LONG_MAP")?-82:-28;
        }
        if (qEnvironmentVariableIntValue("FPS_DIRECT_INSPECT_REAR") != 0)
            m_yaw = 180;
        if (qEnvironmentVariableIntValue("FPS_DIRECT_INSPECT_LEFT") != 0)
            m_yaw = 42;
        const int windowInspection=qEnvironmentVariableIntValue("FPS_DIRECT_INSPECT_WINDOWS");
        if (windowInspection) {
            m_yaw=windowInspection==2 ? 180 : windowInspection==3 ? -90 : 0;
            m_pitch=7;
        }
        m_remoteHost=host;
        m_remotePort=port;
        if(streamEnabled()){
            m_remoteTest=std::make_unique<RemoteRenderTest>();
            setTitle(m_duelSlot?QStringLiteral("硅基2027：智械危机 · 玩家 %1").arg(m_duelSlot):QStringLiteral("硅基2027：智械危机 · 主机渲染"));
            m_remoteTest->state=[this](int mask,int dx,int dy,int buttons){
                const bool present=(mask&256)!=0;
                if(lobby&&present&&!m_remotePresent&&m_remoteTest->input)m_remoteTest->input->write("U 1\n");
                if(lobby && !present)acceptHeld=lobbyHeld=rotating=false;
                m_remotePresent=present;
                if(entering()){m_remoteRight=buttons&2;return;}
                if(m_duelSlot&&m_remoteTest->input&&m_driver.interval()!=activeRenderInterval())
                    m_driver.setInterval(activeRenderInterval());
                m_captured=(!m_remoteTest->production || (mask&128)) && !m_streamPanel.visible;
                const int keys[]={Qt::Key_W,Qt::Key_S,Qt::Key_A,Qt::Key_D,Qt::Key_Space,Qt::Key_R,Qt::Key_Shift};
                for(int i=0;i<7;++i){if(m_captured && (mask&(1<<i)))m_keys.insert(keys[i]);else m_keys.remove(keys[i]);}
                if(m_captured){m_yaw+=dx*m_sensitivity;m_pitch=std::clamp(m_pitch-dy*m_sensitivity*m_verticalScale,-82.,82.);}
                if(m_captured) setPrimary((buttons&1)!=0);
                else resetPrimary();
                if(m_captured && (buttons&2) && !m_remoteRight)alternate();
                m_remoteRight=buttons&2;
            };
            m_remoteTest->key=[this](int code){
                QKeyEvent event(QEvent::KeyPress,code,Qt::NoModifier);keyPressEvent(&event);
                m_keys.remove(code);
            };
            m_remoteTest->probeMotion=[this]{if(!m_duelSlot)m_yaw+=.15;};
            m_remoteTest->pointer=[this](int x,int y,int b){if(lobby)lobbyPointer({x*width()/10000.,y*height()/10000.},b&1);else if(!entering())m_streamPanel.pointer(x,y,b,width(),height());};
            m_streamPanel.close=[this]{setStreamSettings(false);};
            m_remoteTest->connected=[this]{if(m_duelSlot)m_driver.setInterval(activeRenderInterval());setStreamSettings(false);if(lobby&&m_remoteTest->input)m_remoteTest->input->write("U 1\n");if(m_remoteTest->input)m_remoteTest->input->write("R "+QByteArray::number(m_duelSlot?m_duelSlot:1)+" "+QByteArray::number(m_dmaAllowed?1:0)+"\n");};
            saveDelay.setSingleShot(true);
            connect(&saveDelay,&QTimer::timeout,this,[this]{flushSettings();});
            m_streamPanel.dragFinished=[this]{if(viewDirty)saveDelay.start(100);};
            m_streamPanel.changed=[this](int row,double value){
                if(row>=12 && row<=15){
                    auto me=m_session.local();
                    if(!me || me->primed || me->cast>0 || !me->heldSkill.empty())return;
                    int index=row-12;
                    choice[1-index/2]=item(index);
                    m_session.configureSkills(choice);
                    return;
                }
                if(row==0)m_sensitivity=std::clamp(value,MinSensitivity,MaxSensitivity);
                else if(row==1)m_verticalScale=std::clamp(value,.1,2.);
                else if(row==2)m_fov=std::clamp(value,55.,100.);
                else if(row==3 && m_session.map().supply){
                    int s=activeSlot()-1;
                    for(int i=0;i<4;++i){
                        s=(s+(value>0?1:3))%4;
                        if(s>=2 || slotLabel(s+1)!=QStringLiteral("空")){equip(s+1);break;}
                    }
                }
                else if(row==3){m_selectedWeapon=fps::WeaponKind((int(m_selectedWeapon)+int(value)+int(fps::WeaponCount))%int(fps::WeaponCount));m_aimToggled=false;m_aim.reset();}
                else if(row==4 && !m_characterDirectories.isEmpty())m_pendingCharacterIndex=(m_characterIndex+int(value)+m_characterDirectories.size())%m_characterDirectories.size();
                else if(row==5)toggleDmaOverlay();
                else if(row>=7 && row<=11 && m_dmaAllowed){
                    int *opts[]={&m_streamPanel.mode,&m_streamPanel.zone,&m_streamPanel.scope,&m_streamPanel.smooth,&m_streamPanel.overlay};
                    auto &opt=*opts[row-7];int count=row>=10?2:3;
                    opt=(opt+count+int(value))%count;
                    lockResult={};m_dmaActive=false;m_dmaSocket.abort();outstanding.clear();m_dmaRx.clear();
                    if((row==7 || (row==11 && opt)) && !m_dmaEnabled)toggleDmaOverlay();else if(m_dmaEnabled)connectDmaOverlay();
                    qInfo("BOARD_MODE mode=%d enabled=%d",m_streamPanel.mode,int(m_dmaEnabled));
                }
                else if(row==6){m_sensitivity=DefaultSensitivity;m_verticalScale=DefaultVerticalScale;m_fov=78;}
                if(row<3){viewDirty=true;saveDelay.start(450);return;}
                if(row!=3 && row!=4){viewDirty=true;saveDelay.start(180);}
                qInfo("STREAM_SETTING row=%d value=%.6f sensitivity=%.6f vertical=%.3f fov=%.0f",row,value,m_sensitivity,m_verticalScale,m_fov);
            };
            m_remoteTest->extraStats=[this]{
                if(m_remoteTest->diagnostics)for(const auto &[id,gait]:m_worldLocomotion)
                    if(id!=m_session.playerId())qInfo("WORLD_CHARACTER_STATE id=%llu gait_weight=%.3f speed=%.3f",(unsigned long long)id,gait.state().weight,gait.state().speed);
                if(const auto *p=m_session.local())
                    qInfo("REMOTE_GAME_STATE x=%.2f z=%.2f shots=%llu dma=%d weapon=%d scoped=%d aim=%.3f",p->position.x,p->position.z,(unsigned long long)p->shots,m_dmaActive?1:0,int(p->weapon),p->scoped?1:0,m_aim.amount());
                if(m_duelSlot){
                    const auto &v=m_session.view();
                    const auto p1=v.players.find(1),p2=v.players.find(2);
                    if(p1!=v.players.end()&&p2!=v.players.end())qInfo("DUEL_VIEW slot=%d phase=%d tick=%llu p1_x=%.3f p1_z=%.3f p1_hp=%.1f p1_kills=%llu p2_x=%.3f p2_z=%.3f p2_hp=%.1f p2_kills=%llu",m_duelSlot,int(v.phase),(unsigned long long)v.tick,p1->second.position.x,p1->second.position.z,p1->second.hp,(unsigned long long)p1->second.kills,p2->second.position.x,p2->second.position.z,p2->second.hp,(unsigned long long)p2->second.kills);
                }
            };
        }
        m_driver.setTimerType(Qt::PreciseTimer);
        bool renderIntervalOk = false;
        const int requestedRenderInterval =
            qEnvironmentVariableIntValue("FPS_DIRECT_RENDER_INTERVAL_MS", &renderIntervalOk);
        m_renderIntervalMs = renderIntervalOk ? std::clamp(requestedRenderInterval, 1, 16) : 8;
        m_driver.setInterval(activeRenderInterval());
        connect(&m_driver, &QTimer::timeout, this, [this] { tick(); });
        m_clock.start();
        m_wall.start();
        m_presenceReport.start();
        m_dmaReconnect.start();
        initializeDmaOverlay();
        m_driver.start();
        if (qEnvironmentVariableIntValue("FPS_DIRECT_AUTO_CAPTURE") != 0) {
            QTimer::singleShot(700, this, [this] { captureInput(); });
        }
        if (qEnvironmentVariableIntValue("FPS_DIRECT_AUTO_SETTINGS") != 0)
            QTimer::singleShot(1500, this, [this] { openSettings(); });
    }

    bool startWindowless(){
        m_headlessContext=std::make_unique<QOpenGLContext>();
        m_headlessContext->setFormat(QSurfaceFormat::defaultFormat());
        if(!m_headlessContext->create()){qCritical("STREAM_HEADLESS_CONTEXT_ERROR");return false;}
        m_headlessSurface=std::make_unique<QOffscreenSurface>();
        m_headlessSurface->setFormat(m_headlessContext->format());m_headlessSurface->create();
        if(!m_headlessSurface->isValid()||!m_headlessContext->makeCurrent(m_headlessSurface.get())){
            qCritical("STREAM_HEADLESS_SURFACE_ERROR");return false;
        }
        initializeGL();doneRenderCurrent();
        qInfo("STREAM_WINDOWLESS_READY visible=%d",isVisible());
        return true;
    }

    ~DirectClient() override {
        flushSettings();
        m_driver.stop();
        m_remoteTest.reset();
        releaseInput();
        if (renderContext()) {
            makeRenderCurrent();
            if(m_materialTexture)glDeleteTextures(1,&m_materialTexture);
            glDeleteTextures(2,m_sceneMaps);
            m_skyTexture.reset();
            if(m_shadowTexture)glDeleteTextures(1,&m_shadowTexture);
            if(m_shadowFbo)glDeleteFramebuffers(1,&m_shadowFbo);
            m_shadowProgram.removeAllShaders();
            m_skyProgram.removeAllShaders();
            lobbyTarget.reset();
            m_streamTarget.reset();
            for(auto &texture:m_weaponTextures)texture.reset();
            freeMask();releaseRoster();
            gripVao.destroy();gripBuffer.destroy();m_vao.destroy();m_buffer.destroy();m_program.removeAllShaders();
            doneRenderCurrent();
        }
    }

  protected:
    void initializeGL() override {
        initializeOpenGLFunctions();
        if(!m_simpleHands)initializeCharacterLibrary();
        const QByteArray prefix = renderContext()->isOpenGLES()
                                      ? QByteArray("#version 300 es\nprecision highp float;\n")
                                      : QByteArray("#version 330 core\n");
        const QByteArray vertex = prefix + R"(
layout(location=0) in vec3 position;layout(location=1) in vec3 normal;layout(location=2) in vec3 color;layout(location=3) in vec2 uv;layout(location=4) in vec3 material;
uniform mat4 model;uniform mat4 vp;uniform mat3 normalMatrix;uniform vec3 tint;uniform vec3 eye;uniform float glow;
out vec3 vBase;out vec3 vNormal;out vec3 vWorld;out vec2 vUv;out vec3 vMaterial;
void main(){vec4 world=model*vec4(position,1.0);vWorld=world.xyz;vNormal=normalize(normalMatrix*normal);vBase=color*tint;vUv=uv;vMaterial=material;gl_Position=vp*world;}
)";
        const QByteArray fragment = prefix + R"(
in vec3 vBase;in vec3 vNormal;in vec3 vWorld;in vec2 vUv;in vec3 vMaterial;out vec4 fragColor;
uniform vec3 eye;uniform float glow;uniform float scenery;uniform float contactShadow;
uniform sampler2D surfaceNoise;uniform sampler2D sunDepth;uniform mat4 sunVp;uniform float sunReady;uniform float sunBiasScale;
uniform sampler2D sceneEnvironment;uniform float sceneEnvironmentReady;
uniform sampler2D weaponBase;uniform sampler2D weaponNormal;uniform sampler2D weaponOrm;uniform float weaponAtlasReady;
uniform sampler2DArray sceneBase;uniform sampler2DArray sceneNormalRough;uniform float sceneMapsReady;
vec3 weaponLighting(){
  bool textured=vMaterial.z>0.5;
  vec3 base=textured?pow(texture(weaponBase,vUv).rgb,vec3(2.2))*vBase:pow(vBase,vec3(2.2));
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
float sunVisibility(vec3 N,vec3 L){
 vec4 light=sunVp*vec4(vWorld,1.0);vec3 p=light.xyz/light.w*.5+.5;
 if(sunReady<.5||p.z>=1.0||p.z<=0.0||any(lessThan(p.xy,vec2(0)))||any(greaterThan(p.xy,vec2(1))))return 1.0;
 float bias=max(.0010,.0018*(1.0-dot(N,L)))*sunBiasScale,visible=0.0;
 vec2 stepSize=vec2(1.0/2048.0);
 for(int y=-1;y<=1;++y)for(int x=-1;x<=1;++x)
  visible+=p.z-bias<=texture(sunDepth,p.xy+vec2(x,y)*stepSize).r?1.0:0.0;
 return visible/9.0;
}
vec3 sceneLighting(){
 vec3 geometric=normalize(vNormal),N=geometric,L=normalize(vec3(-.342,.831,.440)),V=normalize(eye-vWorld);
 vec3 axis=abs(N),T;vec2 uv;
 if(axis.y>max(axis.x,axis.z)){T=vec3(1,0,0);uv=vec2(vWorld.x,-vWorld.z*sign(N.y));}
 else if(axis.x>axis.z){T=vec3(0,0,-sign(N.x));uv=vec2(-vWorld.z*sign(N.x),vWorld.y);}
 else {T=vec3(sign(N.z),0,0);uv=vec2(vWorld.x*sign(N.z),vWorld.y);}
 T=normalize(T-N*dot(T,N));vec3 B=normalize(cross(N,T));
 float id=floor(-vMaterial.z+.5),rough=.76,metal=0.;vec3 base=pow(max(vBase,vec3(.015)),vec3(2.2));
 // Far snow ridges: use slope, rather than mesh facets, for the rock line.
 if(abs(id-18.)<.1){
  float grain=texture(surfaceNoise,vWorld.xz*.106).r;
  float frost=smoothstep(.67,.95,geometric.y+grain*.19-.13);
  vec3 hillside=mix(vec3(.27,.34,.40),vec3(.79,.86,.93),frost);
  hillside*=.68+.34*max(dot(N,L),0.)+.08*grain;
  return mix(hillside,vec3(.67,.76,.84),smoothstep(20.,210.,length(vWorld-eye))*.72);
 }
 bool snow=id>15.5&&id<17.5;
 if(sceneMapsReady>.5&&(id<3.5||snow)){
  float layer=snow?3.:id-1.,scale=snow?.48:(id<1.5?.38:(id<2.5?.40:.75));
  vec3 reference=snow?vec3(.8,.83,.86):(id<1.5?vec3(.36,.39,.40):(id<2.5?vec3(.105,.11,.105):vec3(.42,.26,.12)));
  vec3 tint=clamp(vBase/reference,vec3(.55),vec3(1.25));
  base=pow(texture(sceneBase,vec3(uv*scale,layer)).rgb,vec3(2.2))*tint;
  vec3 nr=texture(sceneNormalRough,vec3(uv*scale,layer)).rgb;
  vec2 xy=(nr.xy*2.-1.)*(snow?.2:(id<1.5?.42:(id<2.5?.65:.35)));
  N=normalize(T*xy.x+B*xy.y+N*sqrt(max(.05,1.-dot(xy,xy))));rough=clamp(nr.z,.28,1.);
  if(snow)base*=id>16.5?.64:1.07;
 }else if(id>8.5){
  rough=abs(id-10.)<.1?.23:(abs(id-12.)<.1?.25:(abs(id-14.)<.1?.10:.78));
  metal=abs(id-10.)<.1?.65:(abs(id-12.)<.1?.9:.02);
 }else if(id<6.5||id>7.5){
  vec4 grain=texture(surfaceNoise,uv*.65),weather=texture(surfaceNoise,uv*.13);
  base=pow(max(vBase,vec3(.015)),vec3(1.8))*(.72+weather.r*.38+grain.r*.14);
  if(id>7.5){
   float stripe=step(.48,fract((uv.x+uv.y)*.72));
   base=mix(vec3(.012,.016,.018),vec3(.42,.29,.055),stripe);
   float chipped=smoothstep(.56,.69,grain.r)*.65;
   base=mix(base,vec3(.09,.075,.055),chipped);rough=.86;
  }
  metal=id<4.5?.72:.18;rough=id<4.5?.36:(id<5.5?.52:.87);
  N=normalize(N+T*(grain.g-.5)*.025+B*(grain.b-.5)*.025);
 }
 float ao=clamp(vMaterial.x,.35,1.0),visibility=vMaterial.y;
 if(geometric.y>.55)visibility=sunVisibility(geometric,L);
 float NoL=max(dot(N,L),0.),sky=N.y*.5+.5;
 vec3 ambient=mix(vec3(.34,.37,.42),vec3(.58,.65,.73),sky);
 vec3 light=base*(ambient*ao+vec3(2.10,1.94,1.64)*NoL*visibility);
 vec3 H=normalize(V+L);float exponent=mix(10.,110.,1.-rough);
 float spec=pow(max(dot(N,H),0.),exponent)*(exponent+2.)*.018;
 vec3 fresnel=mix(vec3(.04),base,metal);
 light+=fresnel*spec*NoL*visibility;
 if(id>8.5&&id<15.5&&sceneEnvironmentReady>.5){
  vec3 r=reflect(-V,N);vec2 envUv=vec2(atan(r.z,r.x)/6.2831853+.5,asin(clamp(r.y,-1.,1.))/3.14159265+.5);
  vec3 env=pow(textureLod(sceneEnvironment,envUv,rough*5.).rgb,vec3(2.2));
  vec3 f=fresnel+(1.-fresnel)*pow(1.-max(dot(N,V),0.),5.);
  light+=env*f*(1.-rough*.65)*ao*.80;
  if(abs(id-14.)<.1)light+=env*.16;
  if(abs(id-15.)<.1)light+=base*1.2;
 }
 vec3 mapped=pow(max(light,vec3(0))/(max(light,vec3(0))+vec3(.70)),vec3(1./2.2));
 // Lightweight strip-light falloff and contact shading on the snow district.
 // Reuse world coordinates and the existing material pass, without extra lights or shadow maps.
 if(sunBiasScale<.5){
  vec2 edge=abs(vec2(vWorld.x,abs(vWorld.z)-70.))-vec2(8.,7.5);
  if(vWorld.y<-.16 && abs(vWorld.x)<2.08 && abs(vWorld.z)<50.){
   float dz=abs(mod(vWorld.z+3.,6.)-3.);
   float pool=1./(1.+.38*dz*dz+.14*vWorld.x*vWorld.x);
   float corner=smoothstep(0.,.45,2.-abs(vWorld.x)+abs(vWorld.y+3.2));
   if(abs(id-15.)>.1) mapped=mapped*(.42+.75*pool)*(.58+.42*corner)*vec3(.83,.95,1.06);
   mapped+=vec3(.035,.059,.085)*pool;
  }else if(vWorld.y<-.16 && abs(vWorld.x)<7.08 && abs(vWorld.z)<37.){
   float side=step(0.,vWorld.x);
   float dz=(vWorld.z+mix(34.,-18.,side))/mix(4.,3.4,side);
   float pool=1./(1.+3.*pow(abs(fract(dz+.5)-.5),2.)+.14*pow(abs(abs(vWorld.x)-5.4),2.));
   if(abs(id-15.)>.1) mapped*=mix(vec3(.42,.51,.62),vec3(.96,1.09,1.18),pool);
   mapped+=vec3(.032,.059,.083)*pool;
  }else if(snow){
   float edgeDist=length(max(edge,vec2(0.)));
   mapped*=mix(vec3(.58,.65,.73),vec3(1.),smoothstep(0.,2.4,edgeDist));
  }else if(max(edge.x,edge.y)<.1 && id<3.5){
   float seam=abs(fract(vWorld.y/3.2+.5)-.5)*3.2;
   float nearWall=min(abs(edge.x+.30),abs(edge.y+.30));
   float room=geometric.y>.7?nearWall:seam;
   mapped*=vec3(.86,.96,1.025)*(.68+.32*smoothstep(0.,.6,room));
  }
 }
 float fog=clamp((length(vWorld-eye)-32.)*.003,0.,.23);
 return mix(mapped,vec3(.57,.66,.72),fog);
}
void main(){
 if(vMaterial.z>2.5){
    vec3 n=normalize(vNormal);float d=dot(n,normalize(vec3(-.55,.82,.42)));
    float wrap=.83+.152*d+.054*n.y;
    fragColor=vec4(vBase*wrap+vec3(.026,.005,.005)*(1.-wrap),1.);return;
 }
 if(contactShadow>.5){fragColor=vec4(.025,.035,.045,clamp(vBase.r,0.0,1.0));return;}
 if(scenery>.5&&vMaterial.z<-.5){fragColor=vec4(mix(sceneLighting(),vBase*1.28,clamp(glow,0.,1.)),abs(vMaterial.z+14.)<.1?.42:1.);return;}
 if(weaponAtlasReady>.5&&vMaterial.z>.1){fragColor=vec4(mix(weaponLighting(),vBase*1.3,glow),1);return;}
 vec3 N=normalize(vNormal),L=normalize(vec3(-.342,.831,.440)),V=normalize(eye-vWorld);
 vec3 base=vBase;float rough=.8;
 if(scenery>.5){
  vec3 axis=abs(N);vec2 uv=axis.y>max(axis.x,axis.z)?vWorld.xz:(axis.x>axis.z?vWorld.zy:vWorld.xy);
  vec4 fine=texture(surfaceNoise,uv*.65),broad=texture(surfaceNoise,uv*.085);
  float grey=1.0-smoothstep(.05,.22,max(base.r,max(base.g,base.b))-min(base.r,min(base.g,base.b)));
  float concrete=grey*smoothstep(.09,.30,max(base.r,max(base.g,base.b)));
  float steel=(1.0-concrete)*smoothstep(.04,.14,max(base.r,max(base.g,base.b)));
  float weather=(broad.r-.5)*.19+(fine.r-.5)*.085;
  base*=1.0+weather*(.45+.55*concrete);
  // Recessed expansion joints give large walls a readable human scale.
  vec2 panel=abs(fract(uv/vec2(2.0,1.22)+.5)-.5)*vec2(2.0,1.22);
  float seam=1.0-smoothstep(.004,.014,min(panel.x,panel.y));
  base*=1.0-seam*concrete*.12*(1.0-abs(N.y));
  base=mix(base,base*vec3(.79,.72,.62),concrete*(1.0-smoothstep(.08,.70,vWorld.y))*.22);
  N=normalize(N+vec3(fine.g-.5,fine.b-.5,fine.a-.5)*(.035*concrete+.01));
  rough=mix(.88,.42,steel);
 }
 float diffuse=max(dot(N,L),0.0),sky=N.y*.5+.5;
 float visibility=scenery>.5&&N.y>.55?sunVisibility(N,L):1.0;
 vec3 ambient=mix(vec3(.52,.55,.58),vec3(.76,.81,.86),sky);
 float metal=1.0-smoothstep(.12,.38,max(base.r,max(base.g,base.b)));
 float spec=pow(max(dot(N,normalize(L+V)),0.0),mix(12.0,64.0,1.0-rough));
 vec3 lit=base*(ambient+vec3(.61,.56,.47)*diffuse*visibility);
 lit+=vec3(.10,.105,.11)*spec*mix(.16,1.0,metal)*visibility;
 lit=mix(lit,base*1.28,clamp(glow,0.0,1.0));
 float fog=clamp((length(vWorld-eye)-30.0)*.004,0.0,.30);
 if(scenery>.5)lit=pow(max(lit,vec3(0)),vec3(1.0/1.65));
 fragColor=vec4(mix(lit,vec3(.51,.62,.70),fog),1.0);
}
)";
        if (!m_program.addShaderFromSourceCode(QOpenGLShader::Vertex, vertex) ||
            !m_program.addShaderFromSourceCode(QOpenGLShader::Fragment, fragment) ||
            !m_program.link())
            qFatal("DIRECT_CLIENT_SHADER_ERROR: %s", qPrintable(m_program.log()));
        // A tiny deterministic tile supplies multi-scale concrete/paint grain.
        QImage noise(256,256,QImage::Format_RGBA8888);
        auto hash=[](int x,int y,int seed){unsigned n=unsigned((x&255)*374761393u+(y&255)*668265263u+seed*1442695041u);n=(n^(n>>13))*1274126177u;return float(n^(n>>16))/4294967295.f;};
        auto smoothNoise=[&](int x,int y,int grid,int seed){
            const int ix=x/grid,iy=y/grid;float fx=float(x%grid)/grid,fy=float(y%grid)/grid;
            fx=fx*fx*(3-2*fx);fy=fy*fy*(3-2*fy);
            auto h=[&](int a,int b){return hash(a%(256/grid),b%(256/grid),seed);};
            return (h(ix,iy)*(1-fx)+h(ix+1,iy)*fx)*(1-fy)+(h(ix,iy+1)*(1-fx)+h(ix+1,iy+1)*fx)*fy;
        };
        for(int y=0;y<256;++y)for(int x=0;x<256;++x){auto *pixel=noise.scanLine(y)+x*4;
            for(int c=0;c<4;++c)pixel[c]=int(255*(.5*smoothNoise(x,y,32,c+1)+.3*smoothNoise(x,y,8,c+4)+.2*hash(x,y,c+8)));}
        glGenTextures(1,&m_materialTexture);glActiveTexture(GL_TEXTURE1);glBindTexture(GL_TEXTURE_2D,m_materialTexture);
        glTexImage2D(GL_TEXTURE_2D,0,GL_RGBA,256,256,0,GL_RGBA,GL_UNSIGNED_BYTE,noise.constBits());
        glGenerateMipmap(GL_TEXTURE_2D);glTexParameteri(GL_TEXTURE_2D,GL_TEXTURE_MIN_FILTER,GL_LINEAR_MIPMAP_LINEAR);
        glTexParameteri(GL_TEXTURE_2D,GL_TEXTURE_MAG_FILTER,GL_LINEAR);glTexParameteri(GL_TEXTURE_2D,GL_TEXTURE_WRAP_S,GL_REPEAT);glTexParameteri(GL_TEXTURE_2D,GL_TEXTURE_WRAP_T,GL_REPEAT);
        // Six small maps, two arrays: surface identity never adds draw calls.
        const QString sceneFile=qEnvironmentVariable("FPS_DIRECT_SCENE_MESH");
        const QString materialDir=QFileInfo(sceneFile).absolutePath()+"/materials/";
        const char *surfaceNames[]{"concrete","asphalt","wood","snow"};
        m_sceneMapsReady=true;
        glGenTextures(2,m_sceneMaps);
        for(int bank=0;bank<2;++bank){
            glActiveTexture(GL_TEXTURE6+bank);glBindTexture(GL_TEXTURE_2D_ARRAY,m_sceneMaps[bank]);
            auto *extra=renderContext()->extraFunctions();
            extra->glTexImage3D(GL_TEXTURE_2D_ARRAY,0,GL_RGBA8,1024,1024,4,0,GL_RGBA,GL_UNSIGNED_BYTE,nullptr);
            for(int layer=0;layer<4;++layer){
                QImage image(materialDir+surfaceNames[layer]+(bank?"_nr.png":"_base.jpg"));
                if(image.isNull()){m_sceneMapsReady=false;continue;}
                image=image.convertToFormat(QImage::Format_RGBA8888).scaled(1024,1024).mirrored();
                extra->glTexSubImage3D(GL_TEXTURE_2D_ARRAY,0,0,0,layer,1024,1024,1,GL_RGBA,GL_UNSIGNED_BYTE,image.constBits());
            }
            glGenerateMipmap(GL_TEXTURE_2D_ARRAY);
            glTexParameteri(GL_TEXTURE_2D_ARRAY,GL_TEXTURE_MIN_FILTER,GL_LINEAR_MIPMAP_LINEAR);
            glTexParameteri(GL_TEXTURE_2D_ARRAY,GL_TEXTURE_MAG_FILTER,GL_LINEAR);
            glTexParameteri(GL_TEXTURE_2D_ARRAY,GL_TEXTURE_WRAP_S,GL_REPEAT);glTexParameteri(GL_TEXTURE_2D_ARRAY,GL_TEXTURE_WRAP_T,GL_REPEAT);
        }
        qInfo("SCENE_PHOTO_MATERIALS ready=%d resolution=1024 layers=4",m_sceneMapsReady);
        QImage skyImage(materialDir+"sky.jpg");
        if(!skyImage.isNull()){
            m_skyTexture=std::make_unique<QOpenGLTexture>(skyImage.mirrored());
            m_skyTexture->setMinificationFilter(QOpenGLTexture::LinearMipMapLinear);
            m_skyTexture->setMagnificationFilter(QOpenGLTexture::Linear);
            m_skyTexture->setWrapMode(QOpenGLTexture::DirectionS,QOpenGLTexture::Repeat);
            m_skyTexture->setWrapMode(QOpenGLTexture::DirectionT,QOpenGLTexture::ClampToEdge);
        }
        const QByteArray skyVertex=prefix+R"(
uniform mat4 inverseVp;uniform vec3 eye;out vec3 skyRay;
void main(){vec2 p=vec2((gl_VertexID==1)?3.0:-1.0,(gl_VertexID==2)?3.0:-1.0);vec4 world=inverseVp*vec4(p,1,1);skyRay=world.xyz/world.w-eye;gl_Position=vec4(p,1,1);}
)";
        const QByteArray skyFragment=prefix+R"(
in vec3 skyRay;out vec4 fragColor;uniform sampler2D cloudNoise;uniform sampler2D skyPhoto;uniform float skyPhotoReady;
void main(){vec3 ray=normalize(skyRay);float h=clamp(ray.y,0.0,1.0);
 if(skyPhotoReady>.5){vec2 uv=vec2(atan(ray.z,ray.x)/6.2831853+.5,asin(clamp(ray.y,-1.,1.))/3.14159265+.5);fragColor=vec4(texture(skyPhoto,uv).rgb,1);return;}
 vec3 color=mix(vec3(.64,.72,.77),vec3(.26,.45,.68),pow(h,.38));
 float cloud=texture(cloudNoise,ray.xz/(max(.08,ray.y)+.40)*1.3).r;
 cloud=smoothstep(.44,.68,cloud)*smoothstep(.02,.25,ray.y)*.30;
 color=mix(color,vec3(.83,.85,.85),cloud);
 float sun=max(dot(ray,normalize(vec3(-.342,.831,.440))),0.0);
 color+=vec3(.30,.24,.14)*pow(sun,160.0)+vec3(.55,.48,.33)*smoothstep(.99990,.99997,sun);
 fragColor=vec4(color,1);}
)";
        if(!m_skyProgram.addShaderFromSourceCode(QOpenGLShader::Vertex,skyVertex)||
           !m_skyProgram.addShaderFromSourceCode(QOpenGLShader::Fragment,skyFragment)||!m_skyProgram.link())
            qFatal("SKY_SHADER_ERROR: %s",qPrintable(m_skyProgram.log()));
        const QByteArray depthVertex=prefix+"layout(location=0) in vec3 position;uniform mat4 model;uniform mat4 vp;void main(){gl_Position=vp*model*vec4(position,1.0);}";
        if(!m_shadowProgram.addShaderFromSourceCode(QOpenGLShader::Vertex,depthVertex)||
           !m_shadowProgram.addShaderFromSourceCode(QOpenGLShader::Fragment,prefix+"void main(){}")||!m_shadowProgram.link())
            qFatal("SUN_SHADER_ERROR: %s",qPrintable(m_shadowProgram.log()));
        glGenTextures(1,&m_shadowTexture);glActiveTexture(GL_TEXTURE2);glBindTexture(GL_TEXTURE_2D,m_shadowTexture);
        glTexImage2D(GL_TEXTURE_2D,0,GL_DEPTH_COMPONENT24,2048,2048,0,GL_DEPTH_COMPONENT,GL_UNSIGNED_INT,nullptr);
        glTexParameteri(GL_TEXTURE_2D,GL_TEXTURE_MIN_FILTER,GL_NEAREST);glTexParameteri(GL_TEXTURE_2D,GL_TEXTURE_MAG_FILTER,GL_NEAREST);
        glTexParameteri(GL_TEXTURE_2D,GL_TEXTURE_WRAP_S,GL_CLAMP_TO_EDGE);glTexParameteri(GL_TEXTURE_2D,GL_TEXTURE_WRAP_T,GL_CLAMP_TO_EDGE);
        glGenFramebuffers(1,&m_shadowFbo);glBindFramebuffer(GL_FRAMEBUFFER,m_shadowFbo);
        glFramebufferTexture2D(GL_FRAMEBUFFER,GL_DEPTH_ATTACHMENT,GL_TEXTURE_2D,m_shadowTexture,0);
        const GLenum noColor=GL_NONE;renderContext()->extraFunctions()->glDrawBuffers(1,&noColor);renderContext()->extraFunctions()->glReadBuffer(GL_NONE);
        m_shadowAvailable=glCheckFramebufferStatus(GL_FRAMEBUFFER)==GL_FRAMEBUFFER_COMPLETE;
        glBindFramebuffer(GL_FRAMEBUFFER,renderFramebuffer());glActiveTexture(GL_TEXTURE0);
        qInfo("SCENE_SURFACES material_tile=256 shadow_map=2048 shadow_ready=%d",m_shadowAvailable);
        const char *atlasNames[]{"basecolor","normal","orm"};
        m_weaponAtlasReady=true;
        for(int i=0;i<3;++i){
            const QImage image(QString(":/data/weapons/atlas_%1.png").arg(atlasNames[i]));
            if(image.isNull()){m_weaponAtlasReady=false;break;}
            m_weaponTextures[i]=std::make_unique<QOpenGLTexture>(image.mirrored());
            m_weaponTextures[i]->setMinificationFilter(QOpenGLTexture::LinearMipMapLinear);
            m_weaponTextures[i]->setMagnificationFilter(QOpenGLTexture::Linear);
            m_weaponTextures[i]->setWrapMode(QOpenGLTexture::ClampToEdge);
        }
        qInfo("WEAPON_SURFACES atlases_ready=%d",m_weaponAtlasReady);
        initializeRifle();
        rebuild();
        if (!m_simpleHands)finishPreload();
        lobby=entering()&&!m_characterLabels.isEmpty()&&qEnvironmentVariableIsEmpty("FPS_DIRECT_CAPTURE_PATH");
        if(lobby && qEnvironmentVariableIsSet("OSD_PREVIEW_DIR"))previewYaw=0;
        if(lobby){releaseInput();qInfo("LOBBY_READY count=%d",int(m_characterLabels.size()));}
        m_renderer = QString::fromLatin1(reinterpret_cast<const char *>(glGetString(GL_RENDERER)));
        // Asset upload can stall the event loop. Start the handshake only
        // after it completes so local previews cannot time out during loading.
        m_session.connectTo(m_remoteHost,m_remotePort,m_duelSlot?QStringLiteral("玩家%1").arg(m_duelSlot):QStringLiteral("主机玩家"));
        if(m_remoteTest){
            qInfo().noquote()<<"REMOTE_HOST_RENDERER"<<m_renderer;
        }
    }

    // One cinematic per game process. Presence and training start wait for the handoff.
    bool lobby=false, lobbyHeld=false, rotating=false, loadingPreview=false;
    int requestedPreview=-1;
    double previewYaw=0;
    QPointF hoverPoint{-1,-1},dragOrigin;
    double dragStart=0;
    QRectF choiceRect(int i) const {return {67.,218.+i*109.,400.,98.};}
    QRectF enterRect() const {return {67.,576.,400.,68.};}
    QString displayName(int i) const { return m_characterLabels.value(i); }
    int framing=0;
    QRectF frameChoice(int i)const{return {948.+i*92,30,92,42};}
    int framingAt(QPointF pt)const{
        for(int i=0;i<3;i++)if(frameChoice(i).contains(pt))return i;
        return -1;
    }
    void choosePreview(int i){
        if(i<0||i>=m_characterLabels.size())return;
        previewYaw=0;
        requestedPreview=i;previewError.clear();
        loadingPreview=i!=m_characterIndex || !activeModel().ready();
        m_pendingCharacterIndex=loadingPreview?i:-1;
        if(loadingPreview){
            previewLatency.start();
            if(i<int(roster.size()) && roster[i]->full.ready())pollCharacterLoad();
        }else previewLatency.invalidate();
    }
    void enterGame(){
        if(!lobby||loadingPreview||!m_session.haveState()||!activeModel().ready())return;
        m_session.configureSkills(choice);if(m_duelSlot)waitingClock.start();
        lobby=false;cachedCards={};lobbyBackdrop=QImage();parkPhoto=QImage();edgeFade=QImage();rotating=lobbyHeld=acceptHeld=false;
        m_keys.clear();resetPrimary();m_aimToggled=false;
        m_selectedWeapon=fps::WeaponKind::Pistol;m_blade=false;
        if(m_remoteTest)setStreamSettings(false);
        qInfo().noquote()<<"LOBBY_START"<<m_characterLabels.value(m_characterIndex);
    }
    void lobbyPointer(QPointF point,bool down){
        const double scale=std::min(width()/1280.,height()/720.);
        if(scale<=0)return;
        hoverPoint=(point-QPointF(width()/2.,height()/2.))/scale+QPointF(640,360);
        if(down&&!lobbyHeld){
            for(int i=0;i<4;i++)if(pick(i).contains(hoverPoint)){
                choice[1-i/2]=item(i);backdropKey.clear();lobbyHeld=true;return;
            }
            const int framingButton=framingAt(hoverPoint);
            if(framingButton>=0){framing=framingButton;lobbyHeld=true;return;}
            if(enterRect().contains(hoverPoint)){acceptHeld=lobbyHeld=true;return;}
            for(int i=0;i<m_characterLabels.size();++i)
                if(choiceRect(i).contains(hoverPoint))choosePreview(i);
            if(hoverPoint.x()>500){
                rotating=true;dragOrigin=hoverPoint;dragStart=previewYaw;
            }
        }
        if(rotating)previewYaw=std::remainder(dragStart-(hoverPoint.x()-dragOrigin.x())*.55,360.);
        if(!down && acceptHeld){
            acceptHeld=lobbyHeld=false;
            if(enterRect().contains(hoverPoint))enterGame();
            return;
        }
        if(!down)rotating=false;
        lobbyHeld=down;
    }
    struct CardCache { QString key;QImage backdrop,fade; };
    std::array<CardCache,3> cachedCards{};
    QImage lobbyBackdrop;
    QString backdropKey;
    std::unique_ptr<QOpenGLFramebufferObject> lobbyTarget;
    bool warmedLobby=false;
    QElapsedTimer lobbyTime;
    QImage parkPhoto,edgeFade;
    bool acceptHeld=false;
    int lastLobbyFrame=-1;
    double lastLobbyYaw=-999.;
    QColor ice()const {return QColor("#75f6dd");}
    QColor roleColor(int i)const{
        QString name=displayName(i);
        return QColor(name=="Claude"?"#ffac73":name=="Chat GPT"?"#debfff":"#85d5ff");
    }
    static QColor translucent(QColor c,int a){c.setAlpha(a);return c;}
    static void type(QPainter &p,QRectF r,QString text,int size,QColor color,bool bold=false,int align=Qt::AlignLeft){
        QFont font("Noto Sans CJK SC");font.setPixelSize(size);font.setBold(bold);
        p.setFont(font);p.setPen(color);p.drawText(r,align|Qt::AlignVCenter|Qt::TextSingleLine,text);
    }
    static QPainterPath cutBox(QRectF r,double a,double b){
        QPainterPath path;
        path.moveTo(r.left(),r.top()+a);path.lineTo(r.left()+a,r.top());
        path.lineTo(r.topRight());path.lineTo(r.right(),r.bottom()-b);
        path.lineTo(r.right()-b,r.bottom());path.lineTo(r.bottomLeft());path.closeSubpath();
        return path;
    }
    void titleMark(QPainter &p)const {
        p.save();
        p.translate(67,42);
        // The two Chinese glyphs and the custom, single-stroke cut digits share one slope.
        p.shear(-.145,0);
        QPainterPath mark;
        QFont face("Noto Sans CJK SC");face.setPixelSize(76);face.setBold(true);
        mark.addText(0,70,face,QStringLiteral("硅基"));
        auto bb=mark.boundingRect();
        mark=QTransform::fromScale(151/bb.width(),64/bb.height()).map(mark);
        mark.translate(9-mark.boundingRect().left(),-mark.boundingRect().top());
        p.fillPath(mark,QColor("#f4faff"));p.strokePath(mark,QPen(QColor("#f4faff"),1.55));
        QPainterPath two;
        two.moveTo(0,0);two.lineTo(43,0);two.lineTo(50,7);two.lineTo(50,31);two.lineTo(43,38);
        two.lineTo(13,38);two.lineTo(13,50);two.lineTo(50,50);two.lineTo(50,62);two.lineTo(0,62);
        two.lineTo(0,34);two.lineTo(8,26);two.lineTo(37,26);two.lineTo(37,12);two.lineTo(0,12);two.closeSubpath();
        QPainterPath year;
        year.addPath(two);year.addPath(two.translated(114,0));
        year.addPath(cutBox({57,0,50,62},8,8));year.addPath(cutBox({70,12,24,38},3,3));
        year.moveTo(171,0);year.lineTo(221,0);year.lineTo(221,12);year.lineTo(198,62);
        year.lineTo(182,62);year.lineTo(206,12);year.lineTo(171,12);year.closeSubpath();
        QLinearGradient sheen(0,0,0,62);sheen.setColorAt(0,QColor("#b3ffef"));sheen.setColorAt(1,ice());
        p.fillPath(year.translated(178,1),sheen);
        p.restore();
        const QString sub="智械危机";
        for(int j=0;j<4;++j)type(p,{155.+j*64,112,32,39},sub.mid(j,1),24,QColor("#e2f2f5"),true,Qt::AlignCenter);
        p.setPen(QPen(translucent(ice(),165),1.3));
        for(int j=0;j<2;++j){
            p.save(); p.translate(j?462:67,133);if(j)p.scale(-1,1);
            p.drawPolyline(QPolygonF{{0,4},{34,4},{42,-4},{67,-4}});
            p.setBrush(ice());p.drawEllipse(QPointF(68,-4),2,2);
            p.setPen(QPen(translucent(ice(),145),1.3));
            p.drawPolyline(QPolygonF{{0,-3},{23,-3},{28,-8}});p.restore();
        }
    }
    void park(QPainter &p){
        if(parkPhoto.isNull()){
            QImage original(":/lobby/park.jpg");
            // Filter the real level once. Keep the near snow and distant hangar in the same light.
            parkPhoto=original.copy(252,33,1024,576).mirrored(true,false)
                   .scaled(232,131,Qt::IgnoreAspectRatio,Qt::SmoothTransformation)
                   .scaled(1280,720,Qt::IgnoreAspectRatio,Qt::SmoothTransformation);
        }
        p.drawImage(QRectF(0,0,1280,720),parkPhoto);
        QLinearGradient shade(0,0,0,720);
        shade.setColorAt(0,QColor(5,20,35,190));shade.setColorAt(.28,QColor(20,49,77,108));
        shade.setColorAt(.55,QColor(30,60,80,125));shade.setColorAt(.86,QColor(8,27,45,223));
        shade.setColorAt(1,QColor(4,15,26,253));p.fillRect(QRectF(0,0,1280,720),shade);
        QRadialGradient halo(855,261,444);halo.setColorAt(0,QColor(200,233,246,67));
        halo.setColorAt(.68,QColor(120,189,230,18));halo.setColorAt(1,QColor(68,142,198,0));
        p.fillRect(QRectF(0,0,1280,720),halo);
        QLinearGradient g(0,0,1280,0);
        g.setColorAt(0,QColor(6,15,28,253));g.setColorAt(.25,QColor(7,21,35,242));
        g.setColorAt(.365,QColor(8,21,33,206));g.setColorAt(.57,QColor(7,24,41,13));
        g.setColorAt(.74,QColor(6,18,31,9));g.setColorAt(1,QColor(6,18,31,112));
        p.fillRect(QRectF(0,0,1280,720),g);
    }
    void plinth(QPainter &p) const{
        p.save();p.translate(852,647);
        const auto accent=roleColor(m_characterIndex);
        p.save();p.scale(1,.148);
        QRadialGradient glow(0,0,313);glow.setColorAt(0,QColor(8,22,43,130));
        glow.setColorAt(.71,translucent(accent,55));glow.setColorAt(.86,translucent(accent,13));glow.setColorAt(1,Qt::transparent);
        p.fillRect(QRectF(-320,-320,640,640),glow);p.restore();
        p.setBrush(QColor(13,28,44,115));
        p.setPen(QPen(QColor(203,239,251,95),1));p.drawEllipse(QPointF(),231,24);
        p.setBrush(Qt::NoBrush);
        p.setPen(QPen(translucent(accent,185),1.5));
        for(int j:{5,68,130,185,248,310})p.drawArc(QRectF(-246,-29,492,58),j*16,36*16);
        for(int i=0;i<120;++i){
            const double a=i*.05235987756;const int d=i%5?4:10;
            p.setPen(QPen(translucent(accent,i%5?95:178),i%5?1:2));
            p.drawLine(QPointF(std::cos(a)*251,std::sin(a)*31),QPointF(std::cos(a)*(251+d),std::sin(a)*(31+.32*d)));
        }
        p.save();p.scale(1,.136);
        QRadialGradient contact(0,0,147);contact.setColorAt(0,QColor(0,6,12,245));
        contact.setColorAt(.4,QColor(0,6,11,171));contact.setColorAt(1,QColor(0,6,11,0));
        p.fillRect(QRectF(-155,-155,310,310),contact);p.restore();
        p.restore();
    }
    void insignia(QPainter &p,const QString &name,QColor color)const{
        p.save();p.setPen(Qt::NoPen);p.setBrush(color);
        if(name=="Claude"){
            QPainterPath petal;
            petal.moveTo(0,-18);petal.quadTo(6,-12,0,-5);petal.quadTo(-6,-12,0,-18);
            for(int n=0;n<12;++n){p.drawPath(petal);p.rotate(30);}
            p.drawEllipse(QPointF(),3.6,3.6);
        }else{
            for(int side:{-1,1}){
                p.save();p.scale(side,1);QPainterPath symbol;
                if(name=="Deepseek"){
                    symbol.moveTo(0,16);symbol.cubicTo(2,2,18,9,18,-15);
                    symbol.cubicTo(13,-10,4,-14,0,-3);
                }else{
                    symbol.moveTo(1,4);symbol.quadTo(3,-12,19,-13);symbol.quadTo(13,-7,19,6);
                    symbol.quadTo(11,0,11,11);symbol.quadTo(5,4,1,16);
                }
                symbol.closeSubpath();p.drawPath(symbol);p.restore();
            }
        }
        p.restore();
    }
    void card(QPainter &p,int i) const{
        p.save();
        const auto r=choiceRect(i);
        const bool over=r.contains(hoverPoint)&&!rotating;
        const bool on=i==(loadingPreview?requestedPreview:m_characterIndex);
        const auto color=roleColor(i);
        const auto name=displayName(i);
        const QString code=QString(name).remove(' ');
        static const QImage faces[]={QImage(":/lobby/Claude.png"),QImage(":/lobby/ChatGPT.png"),QImage(":/lobby/Deepseek.png")};
        const QImage &face=faces[code=="Claude"?0:code=="ChatGPT"?1:2];
        p.translate(r.x()+(over?4:0),r.y());
        auto mask=cutBox({0,0,400,98},11,14);
        if(on){
            for(int w=4;w<=16;w+=4)p.strokePath(mask,QPen(translucent(color,10),w));
        }
        p.save();p.setClipPath(mask);
        p.fillPath(mask,QColor("#102132"));
        QLinearGradient tint(125,0,400,0);
        tint.setColorAt(0,translucent(color,on?65:over?51:29));tint.setColorAt(1,translucent(color,on?20:over?16:5));
        p.fillPath(mask,tint);
        p.save();
        p.setClipPath(cutBox({0,0,162,98},0,28),Qt::IntersectClip);
        p.drawImage(QRectF(-4,0,168,98),face);
        if(!on&&!over)p.fillRect(QRectF(0,0,163,98),QColor(6,18,34,44));
        p.restore();
        p.setPen(QPen(translucent(color,on?180:70),1.4));p.drawLine(163,72,138,97);
        type(p,{182,0,173,96},name,26,QColor(on||over?"#ffffff":"#dae8f2"),true);
        p.save();p.translate(360,49);insignia(p,name,translucent(color,on?250:over?215:150));p.restore();
        p.setPen(Qt::NoPen);
        if(on){
            p.setBrush(color);p.drawRect(QRectF(0,0,4,98));
            p.drawPolygon(QPolygonF{{367,0},{400,0},{400,32}});
            p.setPen(QPen(QColor("#0c2433"),2.2));
            p.drawPolyline(QPolygonF{{384,9},{388,13},{395,5}});
        }
        p.restore();
        p.strokePath(mask,QPen(on?color:over?translucent(color,175):QColor(170,210,232,64),on?2:1));
        p.restore();
    }
    void action(QPainter &p)const{
        const bool ok=!loadingPreview&&m_session.haveState()&&activeModel().ready();
        const bool focus=ok&&enterRect().contains(hoverPoint);
        const bool held=focus&&acceptHeld;
        const auto r=enterRect();
        p.save();p.translate(r.left(),r.top()+(held?2:0));
        auto path=cutBox({0,0,400,68},12,12);
        QLinearGradient gradient(0,0,400,0);
        const QColor base(!ok?"#7f97a6":held?"#47cbb8":focus?"#c8fff2":"#8cffe1");
        gradient.setColorAt(0,base);gradient.setColorAt(1,!ok||held?base:focus?ice():QColor("#50e1cf"));
        if(focus)p.strokePath(path,QPen(translucent(ice(),50),7));
        p.fillPath(path,gradient);p.setClipPath(path);
        p.setPen(Qt::NoPen);p.setBrush(QColor(4,90,90,33));
        for(int i=0;i<4;++i){
            const double x=8+i*8;
            p.drawPolygon(QPolygonF{{x,68},{x+5,68},{x+33,0},{x+28,0}});
        }
        type(p,{0,-1,400,68},ok?"准备就绪":loadingPreview?"正在加载…":"连接中…",25,QColor("#092730"),true,Qt::AlignCenter);
        p.setBrush(Qt::NoBrush);p.setPen(QPen(QColor("#134852"),3.2));
        for(int j=0;j<2;++j){
            const double x=(focus?351:346)+j*12;
            p.drawPolyline(QPolygonF{{x,25},{x+9,34},{x,43}});
        }
        p.restore();
        if(!previewError.isEmpty()&&!loadingPreview)
            type(p,{67,535,400,39},previewError,15,QColor("#ffba93"));
        else if(m_duelSlot){
            int status=m_session.duelStatus(3-m_duelSlot);
            QString peer=status<0?"同步中":status==0?"未连接":status==1?"正在选角":"已就绪";
            auto color=status==2?ice():status==1?QColor("#ffce95"):QColor("#bbcddd");
            p.setPen(Qt::NoPen);p.setBrush(color);p.drawEllipse(QPointF(73,555),4,4);
            type(p,{87,535,376,39},QString("玩家 %1   %2").arg(3-m_duelSlot).arg(peer),16,color,true);
        }
        // Kept outside the model viewport even for a full-bleed close-up.
        p.save();p.translate(189,678);
        p.setPen(QPen(QColor("#bed4e2"),1.5));p.setBrush(Qt::NoBrush);
        p.drawRoundedRect(QRectF(-7,-10,14,20),7,7);p.drawLine(-6,-2,6,-2);p.drawLine(0,-10,0,-2);
        p.setPen(Qt::NoPen);p.setBrush(ice());p.drawRoundedRect(QRectF(-6,-9,5,6),1.75,1.75);
        type(p,{17,-18,214,36},rotating?"左右拖动中":"按住左键拖动旋转",16,QColor("#c3d7e2"));
        p.restore();
    }
    void drawLens(QPainter &p)const{
        const QStringList labels={"全身","半身","面部"};
        p.save();p.setRenderHint(QPainter::Antialiasing);
        auto path=cutBox({948,30,276,42},8,8);
        p.fillPath(path,QColor(7,22,36,209));p.strokePath(path,QPen(QColor(214,236,245,69),1));
        p.setClipPath(path);
        for(int i=0;i<3;++i){
            auto r=frameChoice(i);
            bool sel=i==framing;
            const QColor ink=sel?QColor("#092732"):QColor("#edf7ff");
            if(sel||i==framingAt(hoverPoint))p.fillRect(r,sel?ice():QColor(155,201,223,68));
            type(p,r.adjusted(34,0,0,0),labels[i],16,ink,true);
            p.save();p.translate(r.left()+20,51);p.setBrush(ink);p.setPen(Qt::NoPen);
            if(i==0){
                p.drawEllipse(QPointF(0,-8),2.3,2.3);
                p.drawRoundedRect(QRectF(-4,-4,8,9),2,2);p.drawRect(QRectF(-2.4,4,4.8,6));
            }else if(i==1){
                p.drawEllipse(QPointF(0,-5),4,4);
                p.drawRoundedRect(QRectF(-7,1,14,8),3,3);
            }else{
                p.drawEllipse(QPointF(),4,5);
                p.setBrush(Qt::NoBrush);p.setPen(QPen(ink,1.5));
                for(int j=0;j<4;++j){p.drawPolyline(QPolygonF{{4,-8},{8,-8},{8,-4}});p.rotate(90);}
            }
            p.restore();
        }
        p.restore();
    }
    void paintLobby(int w,int h){
        const double scale=std::min(width()/1280.,height()/720.);
        if(scale<=0)return;
        if(!lobbyTime.isValid())lobbyTime.start();
        const bool still=qEnvironmentVariableIsSet("OSD_PREVIEW_DIR")||qEnvironmentVariableIsSet("FPS_LOBBY_TIME");
        const int idleFrame=still?0:int(lobbyTime.elapsed()*30/1000);
        int hovered=-1;
        for(int i=0;i<m_characterLabels.size();++i)if(choiceRect(i).contains(hoverPoint))hovered=i;
        const QString key=QString("%1/%2/%3/%4/%5/%6/%7/%8/%9").arg(width()).arg(height()).arg(hovered).arg(m_characterIndex).arg(enterRect().contains(hoverPoint)).arg(loadingPreview?requestedPreview:-1).arg(acceptHeld).arg(rotating).arg(m_session.haveState())
              +QString("/%1/%2/%3/%4/").arg(framing).arg(framingAt(hoverPoint)).arg(m_duelSlot?m_session.duelStatus(3-m_duelSlot):-1).arg(activeModel().ready())+previewError;
        const int factor=w<=1920?2:1;
        const QSize targetSize(w*factor,h*factor);
        if(!lobbyTarget||lobbyTarget->size()!=targetSize){
            QOpenGLFramebufferObjectFormat fmt;fmt.setAttachment(QOpenGLFramebufferObject::CombinedDepthStencil);
            lobbyTarget=std::make_unique<QOpenGLFramebufferObject>(targetSize,fmt);
            backdropKey.clear();
        }
        const QString cardKey=key+QString::fromStdString(choice[0]+choice[1]);
        bool repaint=cardKey!=backdropKey;
        auto &cardCache=cachedCards[std::clamp(m_characterIndex,0,2)];
        if(repaint && cardCache.key==cardKey){
            backdropKey=cardKey;lobbyBackdrop=cardCache.backdrop;edgeFade=cardCache.fade;
        }else if(repaint){
            backdropKey=cardKey;
            lobbyBackdrop=QImage(width(),height(),QImage::Format_RGB32);
            QPainter p(&lobbyBackdrop);
            p.setRenderHints(QPainter::Antialiasing|QPainter::TextAntialiasing|QPainter::SmoothPixmapTransform);
            p.fillRect(lobbyBackdrop.rect(),QColor("#061322"));
            p.translate(width()/2.,height()/2.);p.scale(scale,scale);p.translate(-640,-360);
            park(p);
            if(!framing){plinth(p);drawLens(p);}
            titleMark(p);
            type(p,{67,163,211,43},"选择角色",25,QColor("#f5fbff"),true);
            type(p,{259,165,207,43},m_duelSlot?QString("双人对战    /    玩家 %1").arg(m_duelSlot):QString("单人训练"),17,QColor("#bbd4e3"),false,Qt::AlignRight);
            for(int i=0;i<m_characterLabels.size();++i)card(p,i);
            action(p);
            p.end();
            if(framing){
                // Composite the actual background under the edge of a wing or curl.
                // No seam in the sky when switching into a close-up.
                const QRect sample=QRectF(width()/2.-154*scale,height()/2.-360*scale,85*scale,720*scale).toAlignedRect();
                edgeFade=lobbyBackdrop.copy(sample).convertToFormat(QImage::Format_ARGB32_Premultiplied);
                QPainter fade(&edgeFade);
                fade.setCompositionMode(QPainter::CompositionMode_DestinationIn);
                QLinearGradient ramp(0,0,edgeFade.width(),0);
                ramp.setColorAt(.09,Qt::black);ramp.setColorAt(.31,QColor(0,0,0,211));
                ramp.setColorAt(.78,QColor(0,0,0,28));ramp.setColorAt(1,Qt::transparent);
                fade.fillRect(edgeFade.rect(),ramp);
            }
        }
        if(repaint && cardCache.key!=cardKey)cardCache={cardKey,lobbyBackdrop,edgeFade};
        if(repaint || lastLobbyFrame!=idleFrame || lastLobbyYaw!=previewYaw){
        lastLobbyFrame=idleFrame;
        lastLobbyYaw=previewYaw;

        lobbyTarget->bind();
        glViewport(0,0,targetSize.width(),targetSize.height());
        QOpenGLPaintDevice device(targetSize);
        QPainter screen(&device);
        screen.drawImage(QRect(QPoint(),targetSize),lobbyBackdrop);
        screen.beginNativePainting();
        const auto prevEye=m_eye;const auto prevVp=m_worldVp;
        const bool wristView=qEnvironmentVariableIsSet("OSD_WRIST_VIEW");
        const float zoom=wristView?5.1f:framing==2?3.87f:framing==1?1.87f:1.045f;
        const float center=wristView?.966f:framing==2?(displayName(m_characterIndex)=="Claude"?1.62f:1.54f):framing==1?1.315f:.90f;
        const float span=float(height()/scale/305.)/zoom,wide=float(width()/scale/305.)/zoom;
        QMatrix4x4 proj,view;
        proj.ortho(-wide/2-212.f/305/zoom,wide/2-212.f/305/zoom,-span/2,span/2,.1f,15.f);
        m_eye={0,center+.06,-3.6};view.lookAt(qv(m_eye),QVector3D(0,center,0),QVector3D(0,1,0));
        if(wristView)view.translate(previewYaw<0?-.31f:.31f,0,0);
        m_worldVp=proj*view;
        glDisable(GL_SCISSOR_TEST);glDepthMask(GL_TRUE);glClear(GL_DEPTH_BUFFER_BIT);
        glEnable(GL_SCISSOR_TEST);
        glScissor(int(w*factor/2-151*scale*factor*devicePixelRatio()),0,w*factor,h*factor);
        glEnable(GL_DEPTH_TEST);glDepthFunc(GL_LESS);glActiveTexture(GL_TEXTURE0);
        m_program.bind();m_vao.bind();
        m_program.setUniformValue("sunReady",0.f);
        if(activeModel().ready()){
            activeModel().setLobbyTime(idleFrame/30.f);
            drawWorldCharacter({},float(previewYaw),fps::WeaponKind::Pistol,nullptr,false);
            activeModel().setLobbyTime(-1.f);
        }
        m_vao.release();m_program.release();glDisable(GL_CULL_FACE);glDisable(GL_DEPTH_TEST);
        m_eye=prevEye;m_worldVp=prevVp;
        glDisable(GL_SCISSOR_TEST);
        screen.endNativePainting();
        if(framing){
            screen.save();
            screen.translate(targetSize.width()*.5,targetSize.height()*.5);
            screen.scale(scale*factor*devicePixelRatio(),scale*factor*devicePixelRatio());
            screen.translate(-640,-360);
            screen.drawImage(QRectF(486,0,85,720),edgeFade);
            drawLens(screen);
            screen.restore();
        }
        screen.save();screen.translate(targetSize.width()*.5,targetSize.height()*.5);
        screen.scale(scale*factor*devicePixelRatio(),scale*factor*devicePixelRatio());screen.translate(-640,-360);
        selector(screen);screen.restore();screen.end();
        }
        glBindFramebuffer(GL_READ_FRAMEBUFFER,lobbyTarget->handle());
        glBindFramebuffer(GL_DRAW_FRAMEBUFFER,renderFramebuffer());
        glDisable(GL_SCISSOR_TEST);
        renderContext()->extraFunctions()->glBlitFramebuffer(0,0,targetSize.width(),targetSize.height(),0,0,w,h,GL_COLOR_BUFFER_BIT,GL_LINEAR);
        glBindFramebuffer(GL_FRAMEBUFFER,renderFramebuffer());glViewport(0,0,w,h);
        if(previewLatency.isValid() && !loadingPreview){
            qInfo().noquote()<<"LOBBY_SUBMIT"<<displayName(m_characterIndex)<<"input_to_submit_ms"<<previewLatency.nsecsElapsed()*1.e-6;
            previewLatency.invalidate();
        }
        if(activeModel().ready() && m_session.haveState() && !loadingPreview && qEnvironmentVariableIsSet("OSD_PREVIEW_DIR")){
            static int index=0;
            if(index<6){
                QImage frame(w,h,QImage::Format_RGBA8888);
                glReadPixels(0,0,w,h,GL_RGBA,GL_UNSIGNED_BYTE,frame.bits());
                frame.mirrored().save(qEnvironmentVariable("OSD_PREVIEW_DIR")+"/"+QString::number(index)+".png");
                previewYaw=std::array<double,6>{-55,0,0,55,180,0}[index++];framing=index==2||index>=4?1:index==3?2:0;
                if(index==6)QCoreApplication::quit();
            }
        }

        
    }

    bool introLoaded=false;
    QElapsedTimer introClock,waitingClock;
    int countIn=-1; // -1 cinematic, 0 waiting, 1..3 synchronized countdown
    void paintReady(QPainter &p){
        p.save();
        p.translate(width()*.5,height()*.5);
        const double scale=std::min(width()/1280.,height()/720.);
        p.scale(scale,scale);
        p.fillRect(QRect(-640,-360,1280,720),QColor(3,16,30,countIn?104:26));
        auto title=[&](int y,int px,const QString &text,QColor c){
            QFont f("Sans Serif");f.setPixelSize(px);f.setBold(true);p.setFont(f);
            QRect box(-620,y-px,1240,px*2);
            p.setPen(QColor(0,8,15,180));p.drawText(box.translated(1,3),Qt::AlignCenter,text);
            p.setPen(c);p.drawText(box,Qt::AlignCenter,text);
        };
        const QColor mint("#82f6dd");
        if(countIn){
            title(-132,29,"双方已就绪",mint);
            title(7,184,QString::number(countIn),Qt::white);
            title(146,23,"即将入场",Qt::white);
        }else{
            QLinearGradient shade(0,128,0,360);shade.setColorAt(0,QColor(3,15,28,0));shade.setColorAt(1,QColor(3,15,28,244));
            p.fillRect(QRect(-640,128,1280,232),shade);
            const int secs=int(waitingClock.elapsed()/1000);
            title(226,34,"等待另一位玩家确认角色",Qt::white);
            title(286,25,QString("已等待  %1:%2").arg(secs/60,2,10,QChar('0')).arg(secs%60,2,10,QChar('0')),mint);
        }
        p.restore();
    }
    bool entryDone=false;
    double shot=0; int frameNo=qEnvironmentVariableIntValue("JEEP_FIRST");
    bool entering() const {return lobby||(introLoaded&&!entryDone);}
    static double ease(double t){
        t=std::clamp(t,0.,1.);return t*t*(3.-2.*t);
    }
    // Blend the double-speed approach into the original drift before yaw begins.
    // Integrating smoothstep keeps the camera, chassis and wheels on one clock.
    static constexpr double carStart=2.65, carEnd=5.85;
    static constexpr double approachSpeed=23., brakeAt=1.23, slideTime=1.12;
    static constexpr double blendDuration=.20;
    static constexpr double fastDuration=(brakeAt-1.5*blendDuration)/2.;
    static constexpr double timeSaved=fastDuration+.5*blendDuration;
    static constexpr double introDuration=10.-timeSaved;
    static double entryTime(double elapsed){
        const double t=elapsed-carStart;
        if(t<=0.)return elapsed;
        if(t<=fastDuration)return elapsed+t;
        if(t>=fastDuration+blendDuration)return elapsed+timeSaved;
        const double u=(t-fastDuration)/blendDuration;
        return elapsed+fastDuration+blendDuration*(u-u*u*u*(1.-.5*u));
    }
    void updateEntry(){
        if(qEnvironmentVariableIsSet("JEEP_CAPTURE")&&lobby)enterGame();
        if(lobby||!entering())return;
        if(m_duelSlot && m_session.view().phase==fps::Phase::Ready){
            if(!waitingClock.isValid())waitingClock.start();
            const auto start=m_session.duelIntroAt;
            const auto now=m_wall.msecsSinceReference()+m_wall.elapsed();
            if(start<0 || now<start){
                int n=start<0?0:int(std::min<qint64>(3,(start-now+999)/1000));
                if(n!=countIn){
                    qInfo("DUEL_WAIT slot=%d count=%d at=%lld",m_duelSlot,n,(long long)now);
                    if(!n)waitingClock.restart();
                }
                countIn=n;shot=0;introClock.invalidate();return;
            }
            countIn=-1;
            if(!introClock.isValid()){
                introClock.start();
                qInfo("ENTRY_START live slot=%d at=%lld offset=%lld",m_duelSlot,(long long)now,(long long)(now-start));
            }
            shot=entryTime((now-start)*.001);
            if(shot>=10){entryDone=true;qInfo("ENTRY_COMPLETE live slot=%d at=%lld",m_duelSlot,(long long)now);}
            return;
        }
        countIn=-1;
        if(!introClock.isValid()&&(!m_remoteTest||m_remotePresent||qEnvironmentVariableIsSet("JEEP_CAPTURE"))&&m_session.haveState()){
            introClock.start();qInfo("ENTRY_START live");
        }
        shot=introClock.isValid()?introClock.elapsed()*.001:0.;
        if(qEnvironmentVariableIsSet("JEEP_CAPTURE"))shot=frameNo/double(qEnvironmentVariableIntValue("JEEP_CAPTURE"));
        shot=entryTime(shot);
        if(shot>=10){entryDone=true;if(!m_remoteTest)captureInput();qInfo("ENTRY_COMPLETE live");}
    }
    void paintEntry(QPainter &p){
        if(!entering()||lobby)return;
        if(countIn>=0){paintReady(p);return;}
        double fade=1-ease(shot/.23);
        for(double transition:{2.65,5.85})fade=std::max(fade,1-ease(std::abs(shot-transition)/.16));
        if(fade>0)p.fillRect(QRect(0,0,width(),height()),QColor(0,0,0,int(255*fade)));
    }
    struct ArrivalPose { float x,z,yaw,roll,pitch; };
    static double slideProgress(double t){
        return std::clamp((t-brakeAt)/slideTime,0.,1.);
    }
    ArrivalPose arrival() const {
        if(shot<2.65 || shot>=5.85)return {0,0,-180,0,0};
        const double t=shot-2.65, v=slideProgress(t);
        // Match position and speed at brake onset. Stop at the same door mark.
        const double brakeDistance=.5*approachSpeed*slideTime;
        const double z=t<brakeAt ? approachSpeed*(t-brakeAt)-brakeDistance
                                 : -brakeDistance*(1-v)*(1-v);
        const double turn=ease((v-.055)/.91);
        const double stop=std::max(0.,t-(brakeAt+slideTime-.055));
        const double rebound=std::sin(19*stop)*std::exp(-6.5*stop);
        return {float(6.3*(1-ease((v-.07)/.93))),float(z),
                float(-180*turn-5*rebound),float(-6.2*std::sin(v*fps::Pi)+2.6*rebound),float(-4.5*rebound)};
    }
    void liveView(QMatrix4x4 &view,const fps::Player &player){
        const float sign=player.position.z>0?-1.f:1.f;
        const QVector3D base=qv(player.position),head=qv(m_eye),front=qv(fps::direction(m_yaw,0));
        QVector3D eye,target;
        if(countIn>=0){
            const double a=.28+.14*std::sin(.075*waitingClock.elapsed()*.001);
            eye={float(56*std::cos(a)),77.f,float(-56*std::sin(a))};
            target={0,0,0};
        }else if(shot<2.65){
            const float t=shot/2.65;
            eye={sign*(61-19*t),47-12*t,sign*(-112+29*t)};
            target={-7*sign,2,sign*(-24+14*t)};
        }else if(shot<5.85){
            const float t=ease((shot-2.65)/3.2);
            const auto car=arrival();
            eye=QVector3D(sign*(25.5f-1.5f*t),3.4f+1.4f*t,sign*(6.f-float(fps::GateStopZ)+.60f*car.z));
            target=QVector3D(sign*(30+car.x),1.03f,sign*(car.z-float(fps::GateStopZ)));
        }else{
            const double u=std::clamp((shot-5.85)/3.32,0.,1.);
            const float turn=float(.13*u+.87*u*u);
            const float d=float(1.-ease(u*u));
            const QVector3D side(-front.z(),0,front.x());
            const auto radial=front*float(std::cos(turn*fps::Pi))+side*float(std::sin(turn*fps::Pi));
            eye=head+radial*(14.0f*d)+QVector3D(0,5.4f*d*d,0);
            // Ease into the clear strip between the warehouse eaves and the jeep.
            const float lateral=sign*(base.x()-eye.x());
            if(lateral>0)eye.setX(base.x()-sign*1.16f*std::tanh(lateral/1.16f));
            const float blend=float(ease((u-.83)/.17));
            target=head+QVector3D(0,-.68f*d,0)+qv(fps::direction(m_yaw,m_pitch))*blend;
        }
        if(shot>=5.85 && qEnvironmentVariableIsSet("GRIP_CHECK")){
            const QVector3D side(-front.z(),0,front.x());
            target=base+QVector3D(0,1.34f,0)+front*.24f;
            eye=target+(shot<6.5?front:side)*1.42f;
        }
        m_eye={eye.x(),eye.y(),eye.z()};
        view.setToIdentity();view.lookAt(eye,target,{0,1,0});
    }
    #include "effect.inc"

fps::SkillLoadout choice{"smoke","frag"};
fps::SkillTriggers hot{};
bool cancel=false,pressEdge=false,releaseEdge=false;
bool holding()const{auto p=m_session.local();return hot[0]||hot[1]||(p&&(!p->heldSkill.empty()||p->cast>0));}
void alternate(){if(holding()){cancel=true;m_aimToggled=false;}else m_aimToggled=!m_aimToggled;}
QRectF pick(int i)const{return {1055.+(i%2)*86,126.+(i/2)*50,81,40};}
std::string item(int i)const{return std::array<std::string,4>{"frag","fire","smoke","flash"}[i];}
QString gearName(std::string id)const{
 auto s=fps::findSkill(fps::defaultSkills(),id);return s?QString::fromStdString(s->name):QString();
}
void selector(QPainter&p)const{
 p.save();p.fillRect(QRectF(1000,87,234,143),QColor(5,20,35,222));
 type(p,{1014,91,209,30},"投掷物    /    每组任选一件",15,QColor("#c5ddeb"),true);
 for(int i=0;i<4;++i){
  auto r=pick(i);bool sel=choice[1-i/2]==item(i);
  if(!(i%2))type(p,{1005,r.y(),48,40},i?"V":"G",21,ice(),true,Qt::AlignCenter);
  p.fillRect(r,sel?ice():QColor("#24384a"));
  type(p,r,gearName(item(i)),17,sel?QColor("#092131"):QColor("#bed4e2"),true,Qt::AlignCenter);
 }
 p.restore();
}
static fps::visual::Mesh shell(const std::string &key){
 using V=QVector3D;fps::visual::Mesh out;
 auto tri=[&](V a,V b,V c,V col){
  V n=V::normal(a,b,c);
  for(auto v:{a,b,c})out.push_back({{v.x()*.001f,v.y()*.001f,v.z()*.001f},{n.x(),n.y(),n.z()},{col.x(),col.y(),col.z()},{0,0},{.34f,.38f,0}});
 };
 auto quad=[&](V a,V b,V c,V d,V col){tri(a,b,c,col);tri(a,c,d,col);};
 V metal(.42,.47,.53),dark(.062,.084,.115),gold(.98,.63,.1);
 auto tube=[&](float y,float z,float r,float R,V col,int strips=0){
  int n=strips?strips:40;
  for(int i=0;i<n;i++){
   auto at=[](float a,float y,float r){return V(sin(a)*r,y,cos(a)*r);};
   float a=6.2831853*i/n,b=a+6.2831853/n*(strips?.89:1.);
   auto p=at(a,y,r),q=at(b,y,r),u=at(b,z,R),v=at(a,z,R);
   quad(p,q,u,v,col);tri({0,y,0},q,p,col);tri({0,z,0},v,u,col);
   if(strips){quad(p,v,{0,z,0},{0,y,0},dark);quad(q,{0,y,0},{0,z,0},u,dark);}
  }
 };
 if(key=="fire"){
  V amber(.42,.133,.036);
  tube(-101,-96,31,36,amber);tube(-96,35,36,36,amber);tube(35,60,36,14,amber);
  tube(60,119,14,11,amber);tube(106,118,15,15,metal);
  tube(-72,-6,36.6,36.6,{.91,.75,.44});tube(-52,-24,37,37,{.71,.134,.043});
  tube(100,130,19,14,{.91,.77,.55},13);tube(128,163,10,5,gold,9);
  return out;
 }
 if(key=="frag"){
  V olive(.27,.32,.135);
  tube(-45,46,24,24,dark);tube(-32,33,34,34,dark);
  for(int i=0;i<6;i++){
   float y=-46+i*15.5;
   auto r=[](float h){return 42*sqrt(1-h*h/3400);};
   tube(y,y+14,r(y),r(y+14),olive,14);
  }
  tube(40,47,26,26,gold);
 }else{
  V band=key=="smoke"?V(.08,.68,.85):gold;
  tube(-68,62,33,33,key=="smoke"?metal:dark);
  for(int y:{-68,-58,39,57})tube(y,y+6,35,35,(y==-58||y==39)?band:metal);
  if(key=="flash")for(int i=0;i<5;i++)tube(-49+i*18,-39+i*18,34,34,metal,12);
  else tube(-26,15,34,34,band);
  tube(62,69,32,21,dark);
 }
 float h=key=="frag"?46:69;
 tube(h,h+16,18,16,dark);tube(h+16,h+22,20,20,metal);
 auto bar=[&](V a,V b,float size,V color){
  auto m=fps::visual::segment(a*.001f,b*.001f,size*.001f);
  for(auto v:fps::visual::cylinder()){
   V p=m.map(V(v.position[0],v.position[1],v.position[2])),n=m.mapVector(V(v.normal[0],v.normal[1],v.normal[2])).normalized();
   for(int j=0;j<3;j++){v.position[j]=p[j];v.normal[j]=n[j];v.color[j]=color[j];}out.push_back(v);
  }
 };
 bar({0,h+19,0},{39,h+7,0},5,metal);bar({39,h+7,0},{44,-25,0},5,metal);
 auto ring=[&](int i){return V(-32+16*cos(i*.314159),h+11+16*sin(i*.314159),0);};
 for(int i=0;i<20;i++)bar(ring(i),ring(i+1),2,metal);
 return out;
}
static float easeThrow(float x){x=std::clamp(x,0.f,1.f);return x*x*(3-2*x);}
double returnClock=-10;struct Stroke{
 bool bottle,can,quick,low;
 float draw,join,pull,torso,elbow,flick,follow,down,open;
};
Stroke stroke(const fps::Player &p)const{
 bool b=p.variant==2,c=p.variant==3,f=p.variant==4;
 float t=p.cast>0?p.windup()+p.finish()-p.cast:-1;
 float a=t/p.windup(),u=(t-p.windup())/p.finish();
 float ready=easeThrow(p.equipAge/.31);
 float load=easeThrow(std::min((p.equipAge-.14)/(f?.16:.22),p.pullAge/(p.low?.13:f?.155:b?.29:.23)));
 if(p.cast>0)load=std::max(load,easeThrow((a+.29f)/.59f));
 ready=easeThrow((p.equipAge-.09)/.22);float contact=easeThrow((p.equipAge-.10)/.20)*(1-easeThrow(load*1.55f));
 return {b,c,f,p.low,ready,contact,load,easeThrow((a+.06)/.96),easeThrow((a-.16)/.92),
   easeThrow((a-.38)/.84),easeThrow((u+.09)/.63),easeThrow((u-.44)/.56),easeThrow((a-.82)/.38)};
}
QVector3D betweenPose(QVector3D a,QVector3D b,float t){return a+(b-a)*t;}


void prop(const std::string &key,QMatrix4x4 m){
 draw("gear_"+QString::fromStdString(key),m,{1,1,1});
 if(key=="fire"){
   m.translate(0,.161f,0);m.scale(.014f,.031f+.009f*float(sin(fxTime*24)),.014f);draw("sphere",m,{1,.39,.025},1);
 }
}


void hazardHud(QPainter &p,const fps::Player &me,const fps::Snapshot &s){
 using namespace fps;
 if(!m_worldVpValid||me.hp<=0||s.throwables.empty())return;
 const double scale=std::clamp(std::min(width()/1280.,height()/720.),.62,2.);
 QPointF origin(width()*.5,height()*.5);
 QRectF safe(46*scale,96+44*scale,width()-92*scale,height()-154-88*scale);
 if(safe.isEmpty())return;
 std::vector<QPointF> marks;
 for(const auto &t:s.throwables){
    bool flash=t.skill=="flash",smoke=t.skill=="smoke",fire=t.skill=="fire";
    double far=flash?18:smoke?10:fire?8:12, near=flash?10:smoke?4:fire?3.2:6;
    auto off=t.position-m_eye;
    double dist=off.length();
    if(dist>far)continue;
    const double total=flash?1.8:fire||smoke?6.:1.45;
    double age=total-t.fuse;
    if(t.owner==me.id&&age<.18&&dot(t.velocity,off)>0)continue;
    bool wall=false;
    if(dist>.04)for(const auto &w:m_session.map().walls){
        auto hit=rayBox(m_eye,unit(off),w,dist);
        if(hit&&*hit<dist-.02){wall=true;break;}
    }
    bool ok=false;
    QPointF pos=projectDmaPoint(t.position,ok);
    QPointF at=pos-QPointF(0,39*scale);
    bool edge=!ok||!safe.contains(at);
    QPointF aim=at-origin;
    if(edge){
        auto clip=m_worldVp*QVector4D(qv(t.position),1.f);
        aim=QPointF(clip.x()*width(),-clip.y()*height());
        if(clip.w()<=0)aim.setY(std::abs(aim.y())+.45*height()*std::abs(clip.w()));
        if(aim.manhattanLength()<.01)aim={0,1};
        double tx=(aim.x()>0?safe.right()-origin.x():origin.x()-safe.left())/std::max(.001,std::abs(aim.x()));
        double ty=(aim.y()>0?safe.bottom()-origin.y():origin.y()-safe.top())/std::max(.001,std::abs(aim.y()));
        at=origin+aim*std::min(tx,ty);
    }
    // Reserve space above the two loadout tiles.
    if(std::abs(at.x()-origin.x())<190*scale)at.setY(std::min(at.y(),height()-(me.heldSkill.empty()?145:216)*scale));
    QPointF home=at;
    for(int n=0;n<10;n++){
        bool overlap=false;for(auto m:marks)if(QLineF(m,at).length()<52*scale){overlap=true;break;}
        if(!overlap)break;
        at=home+QPointF(0,(home.y()>origin.y()?-1:1)*54*scale*(n+1));
        if(!safe.contains(at))at=home+QPointF((home.x()>origin.x()?-1:1)*54*scale*(n+1),0);
        if(!safe.contains(at))at=home;
    }
    marks.push_back(at);
    // Ground-triggered items show estimated time to ground, updated after bounces.
    double left=t.fuse;
    if(fire||smoke){
        double vy=t.velocity.y-.5*Gravity*Step;
        left=std::min(left,(vy+std::sqrt(vy*vy+2*Gravity*std::max(0.,t.position.y-ThrowableRadius)))/Gravity);
    }
    double proximity=.60*std::clamp((far-dist)/(far-near),0.,1.)+.40*std::clamp(1.-dist/near,0.,1.);
    double urgent=std::clamp((.5-left)*2.,0.,1.);
    double pulse=.5+.5*std::cos(6.2831853*(2*left-2*std::pow(std::max(0.,.5-left),2)));
    double r=scale*(13+15*proximity+3*proximity*pulse+2*urgent*proximity);
    QColor col=smoke?QColor("#ffb32e"):QColor("#ff303e");
    p.save();p.setOpacity((.6+.4*proximity)*(wall?.72:1.));
    if(!edge&&QLineF(pos,at).length()>r){
        p.setPen(QPen(col,1.7*scale,wall?Qt::DashLine:Qt::SolidLine));
        p.drawLine(at,pos);p.setBrush(col);p.drawEllipse(pos,2.6*scale,2.6*scale);
    }
    p.translate(at);p.scale(r/24,r/24);
    if(edge){
        p.save();p.rotate(std::atan2(aim.y(),aim.x())*180/Pi);
        p.setPen(QPen(QColor(22,12,18),2));p.setBrush(col);
        p.drawPolygon(QPolygonF{{35,0},{25,-8},{27,0},{25,8}});p.restore();
    }
    if(!wall&&proximity>.4){
        p.setPen(Qt::NoPen);QColor halo=col;halo.setAlpha(int(30+85*pulse+55*urgent));p.setBrush(halo);
        p.drawEllipse(QPointF(),26+4*pulse,26+4*pulse);
    }
    p.setBrush(wall?QBrush(Qt::NoBrush):QBrush(col.darker(int(141-33*pulse))));
    p.setPen(QPen(QColor(15,19,26,218),5));p.drawEllipse(QPointF(),21.,21.);
    p.setPen(QPen(wall?col:QColor(255,255,255,140),1.5));p.drawEllipse(QPointF(),20.,20.);
    p.setBrush(Qt::NoBrush);
    p.setPen(QPen(QColor(30,16,20,210),4.5));p.drawEllipse(QPointF(),23.,23.);
    p.setPen(QPen(col,3.4,wall?Qt::DashLine:Qt::SolidLine,Qt::RoundCap));
    p.drawArc(QRectF(-23,-23,46,46),90*16,-int(5760*std::clamp(left/(fire||smoke?std::max(.01,left+age):total),.018,1.)));
    QColor ink=wall?col:QColor(Qt::white);
    p.setPen(QPen(ink,2.5,Qt::SolidLine,Qt::RoundCap,Qt::RoundJoin));
    QPainterPath symbol;
    if(flash){
        symbol.moveTo(-7,1);symbol.lineTo(2,-13);symbol.lineTo(1,-3);symbol.lineTo(8,-3);
        symbol.lineTo(-3,13);symbol.lineTo(-1,1);symbol.closeSubpath();
    }else if(fire){
        symbol.moveTo(0,12);symbol.cubicTo(-16,10,-6,-4,-6,-4);
        symbol.lineTo(-4,1);symbol.cubicTo(2,-6,-2,-10,-1,-13);
        symbol.cubicTo(12,0,12,10,0,12);
        symbol.moveTo(0,10);symbol.cubicTo(-6,7,0,2,1,1);symbol.cubicTo(1,5,6,8,0,10);
    }else if(smoke){
        for(int i=-1;i<=1;i++){double x=i*7;symbol.moveTo(x,8);symbol.cubicTo(x+8,0,x-7,0,x,-10);}
        p.drawLine(QPointF(-10,12),QPointF(10,12));
    }else{
        p.rotate(24);symbol.addRoundedRect(QRectF(-8,-5,16,17),6,6);
        p.drawLine(QPointF(-3,-9),QPointF(7,-9));p.drawLine(QPointF(7,-9),QPointF(12,-2));
        p.drawEllipse(QPointF(-6,-10),3.,3.);
        if(!wall){symbol.addRect(QRectF(-1,-5,2,17));symbol.addRect(QRectF(-8,2,16,2));}
    }
    if(!wall&&!smoke){p.setBrush(ink);p.setPen(Qt::NoPen);if(!flash&&!fire)p.setPen(QPen(ink,1.2));}
    p.drawPath(symbol);p.restore();
 }
}

QImage fog,ember,ash;
void gearHud(QPainter &p,const fps::Player &me,const fps::Snapshot &s){
 using namespace fps;
 p.save();p.setRenderHint(QPainter::Antialiasing);p.setRenderHint(QPainter::SmoothPixmapTransform);
 auto smooth=[](double x){return std::clamp(x,0.,1.);};
 if(!s.fields.empty()&&fog.isNull()){
   if(vapor.isNull())makeVapor();
   fog=ash=ember=vapor;
   for(int y=0;y<128;y++)for(int x=0;x<128;x++){
     auto c=qUnpremultiply(vapor.pixel(x,y));int a=qAlpha(c);double f=qGreen(c)/255.;
     int g=int(115+120*f);
     fog.setPixel(x,y,qPremultiply(qRgba(g-6,g,g+7,a)));
     ash.setPixel(x,y,qPremultiply(qRgba(g/3,g/4,g/5,a)));
     ember.setPixel(x,y,qPremultiply(qRgba(255,int(40+170*f*f),int(75*f*f),a)));
   }
 }
 for(auto &f:s.fields){
    double age=f.duration-f.life;
    Vec3 off=f.position-m_eye;double dist=off.length();
    bool ok;auto c=projectDmaPoint(f.position,ok);
    bool smoke=f.effect==SkillEffect::Smoke,fire=f.effect==SkillEffect::Fire,flash=f.effect==SkillEffect::Flash;
    if(smoke&&dist<fieldRadius(f)*.91){p.fillRect(QRect(0,0,width(),height()),QColor(182,192,199,250));continue;}
    if(!ok||dist>130)continue;
    bool blocked=false;
    for(auto &wall:m_session.map().walls)if(auto h=rayBox(m_eye,unit(off),wall,dist);h&&*h<dist-.12){blocked=true;break;}
    if(blocked)continue;
    double px=std::min(height()*.74,height()*.5*m_worldVp.row(1).toVector3D().length()/std::max(.1,dist));
    auto puff=[&](const QImage &tex,QPointF at,double w,double h,double alpha,double roll){
       p.save();p.translate(at);p.rotate(roll);p.setOpacity(smooth(alpha));p.drawImage(QRectF(-w,-h,2*w,2*h),tex);p.restore();
    };
    auto glow=[&](QPointF at,double r,QColor col){
       QRadialGradient grad(at,std::max(.1,r));grad.setColorAt(0,col);col.setAlpha(0);grad.setColorAt(1,col);
       p.setBrush(grad);p.setPen(Qt::NoPen);p.drawEllipse(at,r,r);
    };
    if(smoke){
       double rad=px*fieldRadius(f);
       for(int j=0;j<32;j++){
          double a=j*2.4+age*.12,h=sqrt((j+.5)/32.);
          puff(fog,c+QPointF(cos(a)*h,-.08-.74*sqrt(1-h*h)*(.6+.4*sin(j*11+age*.57)))*rad,
               .54*rad,.54*rad,.96*smooth(f.life*1.5),j*137+age*6);
       }
    }else if(fire){
       double a=smooth(age*5)*smooth(f.life*2),r=f.radius*a;
       for(int j=0;j<64;j++){
          double t=j*2.39996,k=r*sqrt(j/64.),u=fmod(age*1.65+j*.738,1.);
          auto pt=projectDmaPoint(f.position+Vec3{cos(t)*k,.08,sin(t)*k},ok);if(!ok)continue;
          double h=px*a*(.32+.61*(.5+.5*sin(j+age*9)));
          if(j%4==0)puff(ash,pt-QPointF(0,(.68+u)*px),px*.52,px*.76,.52*(1-u)*a,j+age*20);
          glow(pt,.49*px*a,QColor(255,86,8,142));
          puff(ember,pt-QPointF(sin(8*age+j)*h*.1,h*.51),px*.30*a,h*1.05,.99,sin(j+age*5)*14);
          glow(pt-QPointF(0,h*.19),h*.35,QColor(255,248,139,246));
          p.setPen(QPen(QColor(255,201,50,int(240*(1-u))),2));auto spark=pt-QPointF(.19*sin(t+u*5),u*1.55)*px*a;p.drawLine(spark,spark+QPointF(1,4));
       }
    }else{
       double life=f.life/f.duration,burst=1-life;
       if(!flash)for(int j=0;j<24;j++){
           double a=j*2.4;auto loc=c+QPointF(cos(a),-abs(sin(a))-.28)*px*(.18+burst*(.45+j%5*.42));
           puff(ash,loc,px*.96,px,life*1.8,j*23+burst*46);
           puff(ember,loc,px*.86,px*.82,life*life*2,j*43-burst*30);
       }
       glow(c,px*(flash?5:3),QColor(255,flash?255:184,flash?255:85,int(255*life)));
       for(int j=0;j<48;j++){
          double a=j*2.4;auto dir=QPointF(cos(a),flash?sin(a):-abs(sin(a))*1.36+.4*burst);
          auto to=c+dir*px*(.2+sqrt(burst)*(1+j%8*.45));
          p.setPen(QPen(QColor(255,flash?255:198,flash?255:91,int(255*life)),1+j%3));p.drawLine(to,to-dir*(px*.37*life));
       }
    }
 }
 if(auto spec=findSkill(defaultSkills(),me.heldSkill);spec&&me.primed&&!me.cast){
    auto player=me;player.pitch=m_pitch;player.yaw=m_yaw;
    auto path=predictThrow(m_session.map(),s,player,*spec);bool ok;int j=0;
    for(auto point:path.points){
       auto a=projectDmaPoint(point,ok);if(!ok||a.y()<92||++j%2)continue;
       p.setBrush(ice());p.setPen(QPen(QColor(5,30,45,180),1));p.drawEllipse(a,3.,3.);
    }
    if(!path.points.empty()&&!path.clipped){
       auto a=projectDmaPoint(path.points.back(),ok);
       if(ok){p.setPen(QPen(ice(),3));p.setBrush(Qt::NoBrush);p.drawEllipse(a,17.,7.);}
    }
 }
 p.save();p.translate(width()/2.,height());double k=std::min(width()/1280.,height()/720.);p.scale(k,k);
 for(int i:{1,0}){
   auto id=me.skills[i];if(id.empty())continue;
   double x=i?-157:3;bool on=id==me.heldSkill;double cd=me.skillCooldowns.count(id)?me.skillCooldowns.at(id):0;
   p.fillRect(QRectF(x,-109,154,38),on?ice():QColor(9,20,31,213));
   auto col=on?QColor("#082333"):cd>0?QColor("#a4b7c8"):Qt::white;
   type(p,{x,-109,37,38},i?"G":"V",19,on?col:ice(),true,Qt::AlignCenter);
   type(p,{x+39,-109,108,38},gearName(id)+(cd>0?QString("  %1s").arg(int(ceil(cd))):""),16,col,true);
 }
 if(!me.heldSkill.empty()&&!me.cast){
   p.fillRect(QRectF(-157,-180,314,31),ice());type(p,{-157,-180,314,31},me.low?"低抛   /   松开 Shift 切回高抛":"高抛   /   按住 Shift 低抛",16,QColor("#112332"),true,Qt::AlignCenter);
   p.fillRect(QRectF(-157,-145,314,32),QColor(6,18,34,219));
   type(p,{-157,-145,314,32},me.primed?"松开左键投出  ·  右键取消":"按住左键瞄准  ·  右键取消",16,Qt::white,true,Qt::AlignCenter);
 }
 p.restore();
 hazardHud(p,me,s);
 if(me.blind>0)p.fillRect(QRect(0,0,width(),height()),QColor(246,249,255,int(254*smooth(me.blind*1.22))));
 p.restore();
}


    void paintGL() override {
        pollCharacterLoad();pollPeer();updateEntry();
        QImage clearView;
        QElapsedTimer paint;
        paint.start();
        const qint64 now = m_wall.nsecsElapsed();
        if (m_measuring && m_lastPaintNs > 0)
            m_intervals.push_back((now - m_lastPaintNs) / 1000000.0);
        m_lastPaintNs = now;

        const int outputWidth=int(width()*devicePixelRatio());
        const int outputHeight=int(height()*devicePixelRatio());
        if(lobby&&warmedLobby){
            paintLobby(outputWidth,outputHeight);
            if(m_remoteTest&&(!m_offscreenRender||m_streamPass))m_remoteTest->capture(this,width(),height());
            return;
        }
        if(!lobby&&lobbyTarget)lobbyTarget.reset();
        glViewport(0,0,outputWidth,outputHeight);
        glClearColor(.40f, .52f, .61f, 1.f);
        glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);
        m_viewMuzzleValid = false;
        m_dualMuzzleReady = {false, false};
        m_dualActive = false;
        if (m_ready && m_session.haveState()) {
            const auto *local = m_session.local();
            m_shotEffects.update(local, now * 1e-9);
            updateHits(m_session.view(),local?local->id:0,now*1e-9);
            fps::Player camera = local ? *local : fps::Player{};
            camera.yaw = m_yaw;
            m_eye = fps::eyePosition(m_session.map(), camera);
            if (m_districtPreview)
                m_eye=qEnvironmentVariableIntValue("FPS_DIRECT_LONG_MAP")?fps::Vec3{-17,120,0}:fps::Vec3{38,30,44};
            QMatrix4x4 projection;
            projection.perspective(float(fps::visual::aimedFov(
                                       m_fov, directAimZoom(m_selectedWeapon), m_aim.amount())),
                                   float(width()) / std::max(1, height()), .06f, 400.f);
            QMatrix4x4 view;
            // Render-only recoil of the scene. Keep input, aim and HUD stable.
            if (m_blade && local && local->melee && local->meleeAttacking && local->meleeStage == 2) {
                const auto kick = fps::visual::foreground::cameraAccent(local->meleeTime);
                projection(0,2) -= kick.x();
                projection(1,2) -= kick.y();
            }
            const QVector3D forward = qv(fps::direction(m_yaw, m_pitch));
            const QVector3D right = qv(fps::rightDirection(m_yaw));
            const QVector3D up = QVector3D::crossProduct(right, forward).normalized();
            view.lookAt(qv(m_eye), qv(m_eye) + forward, up);hurtCamera(view,local);

            if(local&&entering()&&!lobby&&shot<9.17){
                liveView(view,*local);
                if(countIn>=0){
                    projection.setToIdentity();
                    projection.perspective(66.f,float(width())/std::max(1,height()),.3f,400.f);
                }else if(shot>=2.65 && shot<5.85){
                    projection.setToIdentity();
                    projection.perspective(39.f+8.f*float(ease((shot-4.1)/1.0)),float(width())/std::max(1,height()),.06f,400.f);
                }else if(shot>=5.85){
                    const float zoom=ease((shot-8.17)/1.);
                    projection.setToIdentity();
                    projection.perspective(30.f+(float(m_fov)-30.f)*zoom,float(width())/std::max(1,height()),.06f,400.f);
                }
            }
            m_vao.bind();
            glDisable(GL_DEPTH_TEST);glDisable(GL_CULL_FACE);glDepthMask(GL_FALSE);
            m_skyProgram.bind();m_skyProgram.setUniformValue("inverseVp",(projection*view).inverted());
            m_skyProgram.setUniformValue("eye",qv(m_eye));m_skyProgram.setUniformValue("cloudNoise",1);
            if(m_skyTexture)m_skyTexture->bind(8);
            m_skyProgram.setUniformValue("skyPhoto",8);m_skyProgram.setUniformValue("skyPhotoReady",m_skyTexture?1.f:0.f);
            glActiveTexture(GL_TEXTURE1);glBindTexture(GL_TEXTURE_2D,m_materialTexture);glActiveTexture(GL_TEXTURE0);
            glDrawArrays(GL_TRIANGLES,0,3);m_skyProgram.release();glDepthMask(GL_TRUE);
            glEnable(GL_DEPTH_TEST);
            glEnable(GL_CULL_FACE);
            m_vao.bind();
            // Invalidate cached vehicle shadows when the overview starts or ends.
            if(m_shadowAvailable && (m_shadowNoVehicles!=overviewWithoutVehicles() ||
               std::abs(m_shadowDoorAmount-m_doorAmount)>.002f || (entering()&&!lobby&&shot>=carStart&&shot<carEnd+.10))){
                QMatrix4x4 lightProjection,lightView;
                const bool longMap=m_ranges.count("field_near");
                if(longMap)lightProjection.ortho(-142.f,142.f,-142.f,142.f,1.f,480.f);
                else lightProjection.ortho(-56.f,56.f,-56.f,56.f,1.f,180.f);
                const QVector3D center(-2,2,0),sun=QVector3D(-.342f,.831f,.440f).normalized();
                lightView.lookAt(center+sun*(longMap?240.f:80.f),center,{0,1,0});m_sunVp=lightProjection*lightView;
                m_worldVp=m_sunVp;m_worldVpValid=true;m_shadowPass=true;
                glBindFramebuffer(GL_FRAMEBUFFER,m_shadowFbo);glViewport(0,0,2048,2048);glDisable(GL_SCISSOR_TEST);glDepthMask(GL_TRUE);glClear(GL_DEPTH_BUFFER_BIT);
                glCullFace(GL_FRONT);
                glEnable(GL_POLYGON_OFFSET_FILL);glPolygonOffset(1.5f,3.f);
                m_shadowProgram.bind();m_shadowProgram.setUniformValue("vp",m_sunVp);
                draw("scene",QMatrix4x4{},{1,1,1});
                drawFieldStations(true,false);
                if(m_ranges.count("district_house"))for(const auto offset:fps::OutpostHouseOffsets)
                    draw("district_house",fps::visual::transform(qv(offset)),{1,1,1});
                if(m_ranges.count("industrial_door")){QMatrix4x4 door;door.translate(-6.6f,0,5.924f);door.rotate(90.f*m_doorAmount,0,1,0);door.translate(6.6f,0,-5.924f);draw("industrial_door",door,{1,1,1});}
                glDisable(GL_POLYGON_OFFSET_FILL);glCullFace(GL_BACK);m_shadowProgram.release();m_shadowPass=false;
                m_shadowDoorAmount=m_doorAmount;
                m_shadowNoVehicles=overviewWithoutVehicles();
                glBindFramebuffer(GL_FRAMEBUFFER,renderFramebuffer());glViewport(0,0,outputWidth,outputHeight);
            }
            m_program.bind();
            if(m_weaponAtlasReady)for(int i=0;i<3;++i)m_weaponTextures[i]->bind(3+i);
            m_program.setUniformValue("weaponBase",3);m_program.setUniformValue("weaponNormal",4);m_program.setUniformValue("weaponOrm",5);
            m_program.setUniformValue("weaponAtlasReady",m_weaponAtlasReady?1.f:0.f);
            for(int bank=0;bank<2;++bank){glActiveTexture(GL_TEXTURE6+bank);glBindTexture(GL_TEXTURE_2D_ARRAY,m_sceneMaps[bank]);}
            m_program.setUniformValue("sceneBase",6);m_program.setUniformValue("sceneNormalRough",7);
            m_program.setUniformValue("sceneMapsReady",m_sceneMapsReady?1.f:0.f);
            if(m_skyTexture)m_skyTexture->bind(8);
            m_program.setUniformValue("sceneEnvironment",8);m_program.setUniformValue("sceneEnvironmentReady",m_skyTexture?1.f:0.f);
            m_program.setUniformValue("sunBiasScale",m_ranges.count("field_near")?.28f:1.f);
            glActiveTexture(GL_TEXTURE1);glBindTexture(GL_TEXTURE_2D,m_materialTexture);m_program.setUniformValue("surfaceNoise",1);
            glActiveTexture(GL_TEXTURE2);glBindTexture(GL_TEXTURE_2D,m_shadowTexture);m_program.setUniformValue("sunDepth",2);
            glActiveTexture(GL_TEXTURE0);m_program.setUniformValue("sunVp",m_sunVp);m_program.setUniformValue("sunReady",m_shadowAvailable&&!qEnvironmentVariableIntValue("FPS_DIRECT_DISABLE_SUN_SHADOWS")?1.f:0.f);
            m_worldVp = projection * view;
            m_worldVpValid = true;
            m_program.setUniformValue("vp", m_worldVp);
            m_program.setUniformValue("eye", qv(m_eye));
            draw("scene", QMatrix4x4{}, {1, 1, 1});
            drawFieldStations(false,false);
            if (m_ranges.count("district_house")) {
                int houseIndex=0;
                for (const auto offset : fps::OutpostHouseOffsets) {
                    const auto center = qv(offset)+QVector3D{-4,2.5f,2};
                    const auto delta = center-qv(m_eye);
                    // Conservative sphere/frustum test: retain nearby houses
                    // and anything whose bounds overlap the current view.
                    const float ahead=QVector3D::dotProduct(delta,forward);
                    const float side=std::abs(QVector3D::dotProduct(delta,right));
                    const float halfFov=float(m_fov)*.5f*3.14159265f/180.f;
                    const float horizontalTangent=std::tan(halfFov)*float(width())/std::max(1,height());
                    const bool visible=(entering()&&!lobby) || delta.length()<16 ||
                        (ahead>-12 && side<std::max(0.f,ahead)*horizontalTangent+18);
                    if (visible) {
                        const QVector3D colors[]={{.96f,1.02f,1.05f},{1.08f,1.f,.91f},{.92f,1.05f,.98f}};
                        draw("district_house",fps::visual::transform(qv(offset)),colors[houseIndex]);
                    }
                    ++houseIndex;
                }
            }
            const auto &worldMap = m_session.map();
            if (m_ranges.count("industrial_door")) {
                QMatrix4x4 doorModel;
                doorModel.translate(-6.6f, 0, 5.924f);
                doorModel.rotate(90.f * m_doorAmount, 0, 1, 0);
                doorModel.translate(6.6f, 0, -5.924f);
                draw("industrial_door", doorModel, {1, 1, 1});
            }
            drawTables(worldMap);
            if(!entering()&&qEnvironmentVariableIsSet("PEER_PHOTO")){
                for(auto &[id,a]:m_session.view().players)if(id!=m_session.playerId()){
                    auto c=qv(a.position)+QVector3D(0,1,0);
                    QMatrix4x4 spin;spin.rotate(-a.yaw,0,1,0);
                    QMatrix4x4 v;v.lookAt(c+spin.mapVector({1.35f,.10f,-3.05f}),c,{0,1,0});
                    m_worldVp.setToIdentity();m_worldVp.perspective(54.f,float(outputWidth)/outputHeight,.01f,20.f);m_worldVp*=v;
                    m_program.setUniformValue("vp",m_worldVp);
                }
            }
            captureMask(outputWidth,outputHeight);
            const bool characterShowcase = qEnvironmentVariableIntValue("FPS_DIRECT_CHARACTER_SHOWCASE") != 0;
            constexpr fps::WeaponKind showcaseWeapons[] = {
                fps::WeaponKind::Rifle, fps::WeaponKind::Sniper,
                fps::WeaponKind::Pistol, fps::WeaponKind::Smg};
            for (const auto &target : m_session.view().targets) {
                const bool showcase = characterShowcase && target.id >= 1 && target.id <= 4;
                // The local showcase server supplies four fixed targets. Keep
                // them visible after hits so every weapon pose remains inspectable.
                if(entering())continue; if (target.hp > 0)
                    drawWorldCharacter(qv(target.position), 180.f,
                                       showcase ? showcaseWeapons[target.id - 1] : fps::WeaponKind::Rifle,
                                       nullptr, true,nullptr,target.id);

            }
            for (const auto &[id, player] : m_session.view().players) {
                if (countIn>=0 || !local || id == local->id || player.hp <= 0)
                    continue;
                QMatrix4x4 model;
                model.translate(qv(player.position));
                model.rotate(float(-player.yaw), 0, 1, 0);
                const auto gait=m_worldLocomotion.find(id);
                drawWorldCharacter(qv(player.position),float(player.yaw),player.weapon,
                    gait==m_worldLocomotion.end()?nullptr:&gait->second.state(),player.grounded,&player);
            }
            if(!entering()&&qEnvironmentVariableIsSet("PEER_PHOTO")){
                static int step=0;
                for(auto &[id,a]:m_session.view().players){
                    if(id==m_session.playerId()||!appearance(QString::fromStdString(a.appearance)))continue;
                    if(qEnvironmentVariableIsSet("KNIFE_PHOTO")){
                        if(!a.melee||step>=4)continue;
                        float pitch=peerAim[id].pitch;
                        if((step==0&&std::abs(pitch)>8)||(step==1&&pitch<28)||(step==2&&pitch>-28)||(step==3&&!a.meleeAttacking))continue;
                        qInfo()<<"KNIFE_PHOTO"<<id<<step<<pitch<<a.meleeAttacking;
                    }else if(step>=2||peerAim[id].rise<(step?.99f:0.f))continue;
                    auto old=m_worldVp;
                    auto c=qv(a.position)+QVector3D(0,1.34f,0);
                    QMatrix4x4 spin;spin.rotate(-a.yaw,0,1,0);
                    QMatrix4x4 v;v.lookAt(c+spin.mapVector({-1.55f,.075f,-1.35f}),c,{0,1,0});
                    m_worldVp.setToIdentity();m_worldVp.perspective(33.f,float(outputWidth)/outputHeight,.01f,8.f);m_worldVp*=v;
                    glClear(GL_COLOR_BUFFER_BIT|GL_DEPTH_BUFFER_BIT);
                    drawWorldCharacter(qv(a.position),a.yaw,a.weapon,&m_worldLocomotion[id].state(),false,&a);
                    QImage img(outputWidth,outputHeight,QImage::Format_RGBX8888);
                    glReadPixels(0,0,outputWidth,outputHeight,GL_RGBA,GL_UNSIGNED_BYTE,img.bits());
                    img.mirrored().scaledToWidth(640).save(QString(qEnvironmentVariable("KNIFE_LABEL","guard")+"%1-%2.png").arg(m_duelSlot).arg(step++));
                    m_worldVp=old;m_program.setUniformValue("vp",old);
                }
            }
            // Remote rounds get a single depth-tested world cue. The local
            // cue is painted once after the foreground view model.
            for(const auto &t:m_session.view().throwables){
                QMatrix4x4 m;m.translate(qv(t.position));m.rotate(float(t.fuse*480),1,.3,0);prop(t.skill,m);
            }
            for (const auto &trace : m_session.view().traces) {
                if (local && trace.owner == local->id) continue;
                const auto motion = trace.to - trace.from;
                const double t = fps::visual::traceProgress(trace);
                if (t < 0 || t >= 1 || motion.length() < .01) continue;
                const auto end = trace.from + motion * (.10+.90*t);
                const auto start = end - fps::unit(motion) * std::min(.28, motion.length()*.09);
                draw("cylinder", fps::visual::segment(qv(start), qv(end), .025f),
                     {1.15f,.68f,.17f}, 1.f);
            }
            drawFieldStations(false,true);
            if(local&&entering()&&!lobby&&shot>8.74&&shot<9.01){
                clearView=QImage(outputWidth,outputHeight,QImage::Format_RGBX8888);
                glReadPixels(0,0,outputWidth,outputHeight,GL_RGBA,GL_UNSIGNED_BYTE,clearView.bits());
            }
            if(local&&entering()&&!lobby&&shot>=5.85&&shot<9.01)
                drawWorldCharacter(qv(local->position),float(m_yaw),local->weapon,nullptr,true,local);
            if (local && local->hp > 0 && !m_districtPreview && (!entering()||shot>=9.17)) {
                glClear(GL_DEPTH_BUFFER_BIT);
                QMatrix4x4 weaponProjection;
                weaponProjection.perspective(64.f, float(width()) / std::max(1, height()), .015f, 10.f);
                bool gearActive=!local->heldSkill.empty()||local->cast>0;
                bool holster=gearActive&&local->equipAge<.09&&local->cast<=0;
                if(gearActive)returnClock=fxTime;
                float lower=holster?easeThrow(local->equipAge/.09):gearActive?0.f:1-easeThrow((fxTime-returnClock)/.21);
                weaponProjection.translate(.06f*lower,-.48f*lower,0);
                weaponProjection.rotate(-24*lower,1,0,0);
                m_program.setUniformValue("vp", weaponProjection);
                m_program.setUniformValue("eye", QVector3D{});
                hurtWeapon(weaponProjection);if((gearActive&&!holster)||(!gearActive&&m_blade))drawKnife(*local,weaponProjection);
                else {
                const auto &spec = fps::weaponSpec(m_selectedWeapon);
                const auto &magazine = local->magazines[std::size_t(m_selectedWeapon)];
                const float reloadProgress =
                    magazine.reloadRemaining > 0
                        ? float(1 - magazine.reloadRemaining / std::max(.001, spec.reloadSeconds))
                        : 0.f;
                const float recoil = float(std::clamp(local->cooldown / std::max(.001, spec.interval), 0., 1.));
                const auto hip = fps::visual::transform({.29f, -.25f, -.48f}, {.8f, .8f, .8f});
                QMatrix4x4 sightFrame;
                sightFrame.translate(m_selectedWeapon == fps::WeaponKind::Rifle && m_rifle.ready()
                                         ? m_rifle.sight
                                         : fps::visual::weaponSight(m_selectedWeapon));
                QMatrix4x4 motion;
                if (m_selectedWeapon == fps::WeaponKind::Pistol)
                    // The hip pose needs this lift, but carrying it into ADS
                    // moves the front sight hundreds of pixels above centre.
                    motion.translate(0, .13f * (1.f - fps::visual::aimWeight(m_aim.amount())), 0);
                if (reloadProgress > 0) {
                    const float reloadArc = std::sin(std::clamp(reloadProgress, 0.f, 1.f) *
                                                     3.14159265358979323846f);
                    motion.translate(0, -.28f * reloadArc, .12f * reloadArc);
                    motion.rotate(-30.f * reloadArc, 0, 0, 1);
                }
                motion.translate(0, -.025f * recoil, .035f * recoil);
                motion.rotate(4.f * recoil, 1, 0, 0);
                const float aim = m_aim.amount();
                QMatrix4x4 gun, secondGun;
                bool dual = false;
                const auto poseName = QStringLiteral("fp_") + fps::visual::characterPose(m_selectedWeapon);
                const bool characterPoseReady = activeModel().ready() &&
                                                activeModel().asset().poses.count(poseName) != 0;
                if (characterPoseReady) {
                    const auto &binding = activeModel().pose(poseName);
                    dual = binding.dualWield && m_selectedWeapon == fps::WeaponKind::Smg;
                    m_dualActive = dual;
                    if(dual)motion.translate(0,.085f*(1.f-fps::visual::aimWeight(aim)),0);
                    const auto boundGun = fps::visual::transform(
                        binding.gunOrigin,
                        {binding.gunScale, binding.gunScale, binding.gunScale});
                    const auto &gait = m_worldLocomotion[m_session.playerId()].state();
                    motion.translate(0, fps::visual::jumpViewOffset(gait)*(1.f-fps::visual::aimWeight(aim)), 0);
                    auto staging = directViewmodelStage(m_selectedWeapon);
                    if(dual){staging.setToIdentity();staging.translate(0,-.058f,-.15f);staging.scale(.93f);}
                    const auto aimGun = dual ? fps::visual::transform(
                        (binding.gunOrigin+binding.leftGunOrigin)*.5f,
                        {binding.gunScale,binding.gunScale,binding.gunScale}) : boundGun;
                    const auto stagedGun = staging * aimGun;
                    auto characterMotion = fps::visual::aimDownSightPose(
                                               stagedGun, sightFrame, aim,
                                               directEyeRelief(m_selectedWeapon)) *
                                           staging * motion;
                    // Keep the calibrated hands and weapon locked together.
                    // At full ADS shrink the complete viewmodel around the
                    // sight point, then bias the shouldered assembly slightly
                    // right/down. The authoritative shot and HUD reticle stay
                    // centred, while the gun no longer sits on the player's
                    // chest centreline and the sleeves do not frame the target.
                    if (m_selectedWeapon != fps::WeaponKind::Sniper &&
                        m_selectedWeapon != fps::WeaponKind::Rifle && aim > 0) {
                        const float ads = fps::visual::aimWeight(aim);
                        const float shrink =
                            m_selectedWeapon == fps::WeaponKind::Pistol ||
                                    m_selectedWeapon == fps::WeaponKind::Smg
                                ? 1.f - .10f * ads
                                : 1.f - .08f * ads;
                        const auto sightPoint =
                            (characterMotion * boundGun * sightFrame).map(QVector3D{});
                        QMatrix4x4 viewScale;
                        viewScale.translate(sightPoint);
                        viewScale.scale(shrink);
                        viewScale.translate(-sightPoint);
                        QMatrix4x4 shoulderBias;
                        shoulderBias.translate(dual ? 0.f : .105f * ads, -.022f * ads, 0);
                        characterMotion = shoulderBias * viewScale * characterMotion;
                    }
                    if (m_selectedWeapon != fps::WeaponKind::Sniper || aim < .78f) {
                        m_vao.release();
                        m_program.release();
                        activeModel().draw(poseName, characterMotion, weaponProjection, {}, 0, true);
                        m_program.bind();
                        m_vao.bind();
                        m_program.setUniformValue("vp", weaponProjection);
                        m_program.setUniformValue("eye", QVector3D{});
                    }
                    gun = characterMotion * boundGun;
                    if(dual)secondGun=characterMotion*fps::visual::transform(binding.leftGunOrigin,
                        {binding.gunScale,binding.gunScale,binding.gunScale});
                } else {
                    gun = fps::visual::aimDownSightPose(
                              hip, sightFrame, aim, directEyeRelief(m_selectedWeapon)) *
                          motion * hip;
                    if (m_selectedWeapon != fps::WeaponKind::Sniper &&
                        m_selectedWeapon != fps::WeaponKind::Rifle && aim > 0) {
                        const float ads = fps::visual::aimWeight(aim);
                        const float shrink =
                            m_selectedWeapon == fps::WeaponKind::Pistol ||
                                    m_selectedWeapon == fps::WeaponKind::Smg
                                ? 1.f - .10f * ads
                                : 1.f - .08f * ads;
                        const auto sightPoint = (gun * sightFrame).map(QVector3D{});
                        QMatrix4x4 viewScale;
                        viewScale.translate(sightPoint);
                        viewScale.scale(shrink);
                        viewScale.translate(-sightPoint);
                        QMatrix4x4 shoulderBias;
                        shoulderBias.translate(.105f * ads, -.022f * ads, 0);
                        gun = shoulderBias * viewScale * gun;
                    }
                }
                // The lean renderer has no PBR optic textures. Once the eye
                // reaches a magnified optic, the clean reticle overlay replaces
                // opaque lens/receiver geometry that would otherwise block the
                // target. The weapon remains visible throughout the raise.
                const bool insideOptic = aim > .75f && m_selectedWeapon == fps::WeaponKind::Sniper;
                updateViewMuzzleScreen(weaponProjection, gun);
                if(dual)updateViewMuzzleScreen(weaponProjection,secondGun,1);
                if (!insideOptic) {
                    // Private character arms remain visible through full ADS.
                    // The fallback model uses its own hands when no calibrated
                    // character pack is active.
                    drawViewWeapon(m_selectedWeapon, gun, !characterPoseReady,
                                   reloadProgress, recoil);
                    if(dual)drawViewWeapon(m_selectedWeapon,secondGun,false,reloadProgress,recoil);
                }
                }
            }
            m_vao.release();
            m_program.release();
            glDisable(GL_CULL_FACE);
            glDisable(GL_DEPTH_TEST);
        }

        QOpenGLPaintDevice streamPaintDevice(QSize(outputWidth,outputHeight));
        streamPaintDevice.setDevicePixelRatio(devicePixelRatio());
        QPainter painter;
        if(m_streamPass)painter.begin(&streamPaintDevice);else painter.begin(this);
        if(!clearView.isNull()){
            painter.setOpacity(ease((shot-8.74)/.27));
            painter.drawImage(QRect(0,0,width(),height()),clearView.mirrored());
            painter.setOpacity(1.);
        }
        if(!entering()||shot>=9.17){
        painter.setOpacity(entering()?ease((shot-9.17)/.26):1.);
        painter.setRenderHint(QPainter::Antialiasing, false);
        painter.fillRect(QRect(0, 0, width(), 92), QColor(9, 20, 30, 235));
        if(m_session.map().supply){
            painter.fillRect(QRect(0,98,std::min(479,width()/2),58),QColor(9,20,30,168));
            if(!m_blade)painter.fillRect(QRect(width()-340,height()-58,340,58),QColor(9,20,30,200));
            else painter.fillRect(QRect(width()-155,171,155,39),QColor(9,20,30,168));
        }else painter.fillRect(QRect(0,height()-58,width(),58),QColor(9,20,30,235));
        paintProjectileEffects(painter);
        if(m_dmaAllowed)paintDmaOverlay(painter);

        painter.setPen(QColor("#e7f2f3"));
        painter.setFont(QFont(QStringLiteral("Sans Serif"), 16, QFont::Bold));
        painter.drawText(20, 31, QStringLiteral("硅基2027：智械危机"));

        painter.setPen(QColor("#9ab3bd"));
        painter.setFont(QFont(QStringLiteral("Sans Serif"), 9));
        painter.drawText(20, 53, m_duelSlot?QStringLiteral("V3.5.0 双人对战 · 玩家%1 · %2%3").arg(m_duelSlot).arg(m_dmaAllowed?QStringLiteral("DMA可用 / P切换"):QStringLiteral("标准客户端 / 无DMA")).arg(qEnvironmentVariableIntValue("FPS_STREAM_VIRTUAL_DISPLAY")?QStringLiteral(" · 虚拟显示验证"):QString()):m_remoteTest?QStringLiteral("雪岭工业区  ·  F 拾取或开门  ·  1 / 2 主武器  ·  3 刀  ·  4 手枪"):QStringLiteral("雪岭工业区  ·  F 拾取或开门  ·  1 / 2 主武器  ·  3 刀  ·  4 手枪"));

        const auto *local = m_session.local();
        if (local && m_session.map().interactiveDoorWall >= 0 &&
            m_session.map().interactiveDoorWall < int(m_session.map().walls.size())) {
            const auto &leaf = m_session.map().walls[std::size_t(m_session.map().interactiveDoorWall)];
            if (std::hypot(local->position.x - leaf.center.x,
                           local->position.z - leaf.center.z) <= 2.7) {
                painter.setPen(QColor("#fff0b0"));
                painter.setBrush(QColor(8, 17, 22, 205));
                const QRect prompt(width() / 2 - 115, height() / 2 + 82, 230, 38);
                painter.drawRoundedRect(prompt, 6, 6);
                painter.setFont(QFont(QStringLiteral("Sans Serif"), 11, QFont::Bold));
                painter.drawText(prompt, Qt::AlignCenter,
                                 m_session.map().doorOpen ? QStringLiteral("F  关门")
                                                          : QStringLiteral("F  开门"));
            }
        }
        const auto phase = m_session.haveState() ? m_session.view().phase : fps::Phase::Ready;
        const int seconds = m_session.haveState() ? int(std::ceil(m_session.view().remaining)) : 0;
        painter.setPen(QColor("#85e0d0"));
        painter.setFont(QFont(QStringLiteral("Sans Serif"), 17, QFont::Bold));
        painter.drawText(QRect(width() / 2 - 90, 10, 180, 32), Qt::AlignCenter,
                         QStringLiteral("%1:%2")
                             .arg(seconds / 60, 2, 10, QChar('0'))
                             .arg(seconds % 60, 2, 10, QChar('0')));
        painter.setFont(QFont(QStringLiteral("Sans Serif"), 9, QFont::Bold));
        painter.drawText(QRect(width() / 2 - 130, 44, 260, 23), Qt::AlignCenter,m_duelSlot&&phase==fps::Phase::Ready?QStringLiteral("等待两名玩家连接"):phaseLabel(phase));
        if(m_duelSlot){
            const auto &players=m_session.view().players;
            auto a=players.find(1),b=players.find(2);
            painter.setFont(QFont(QStringLiteral("Sans Serif"),10,QFont::Bold));
            painter.drawText(QRect(width()/2-120,66,240,22),Qt::AlignCenter,QStringLiteral("玩家1  %1 : %2  玩家2").arg(a==players.end()?0:a->second.kills).arg(b==players.end()?0:b->second.kills));
        }

        const int buttonY = 18;
        const int buttonW = 108;
        const int buttonGap = 10;
        const int buttonX = width() - 3 * buttonW - 2 * buttonGap - 20;
        painter.setPen(QColor("#bcd4da"));
        painter.setBrush(QColor("#203b4c"));
        painter.drawRoundedRect(QRect(buttonX, buttonY, buttonW, 42), 6, 6);
        painter.drawRoundedRect(QRect(buttonX + buttonW + buttonGap, buttonY, buttonW, 42), 6, 6);
        painter.drawRoundedRect(QRect(buttonX + 2 * (buttonW + buttonGap), buttonY, buttonW, 42), 6, 6);
        painter.setFont(QFont(QStringLiteral("Sans Serif"), 10, QFont::Bold));
        painter.drawText(QRect(buttonX, buttonY, buttonW, 42), Qt::AlignCenter,
                         !m_dmaAllowed?QStringLiteral("玩家2 无DMA"):QStringLiteral("P  %1").arg(m_dmaEnabled ? m_streamPanel.label()
                                                                      : QStringLiteral("DMA 关")));
        painter.drawText(QRect(buttonX + buttonW + buttonGap, buttonY, buttonW, 42), Qt::AlignCenter,
                         QStringLiteral("F9  重开本轮"));
        painter.drawText(QRect(buttonX + 2 * (buttonW + buttonGap), buttonY, buttonW, 42), Qt::AlignCenter,
                         QStringLiteral("F12  退出"));

        painter.setPen(QColor("#9ab3bd"));
        painter.setFont(QFont(QStringLiteral("Sans Serif"), 9));
        const QString status = m_remoteTest?QStringLiteral("显示 %1 FPS · 主机 %2 FPS · 控制 %3 ms · %4")
            .arg(m_remoteTest->clientFps,0,'f',0).arg(m_displayFps,0,'f',0).arg(m_remoteTest->clientRtt,0,'f',0)
            .arg(m_captured?QStringLiteral("Alt释放 / Esc设置"):QStringLiteral("点击画面继续 / Esc设置")):
            QStringLiteral("%1 FPS · RTT %2 ms · %3")
                                   .arg(m_displayFps, 0, 'f', 1)
                                    .arg(m_session.rtt(), 0, 'f', 1)
                                   .arg(m_captured ? QStringLiteral("鼠标已捕获，Alt 释放")
                                                    : QStringLiteral("点击画面捕获鼠标"));
        if (status != m_hudText) {
            m_hudText = status;
            m_hudStatic.setText(status);
            m_hudStatic.prepare(QTransform{}, painter.font());
        }
        painter.drawStaticText(QPointF(20, 69), m_hudStatic);

        if (local) {
            const auto &spec = fps::weaponSpec(m_selectedWeapon);
            const auto &magazine = local->magazines[std::size_t(m_selectedWeapon)];
            painter.fillRect(QRect(width() - 270, 106, 250, 58), QColor(8, 23, 31, 220));
            painter.setPen(QColor("#8fe6c7"));
            painter.setFont(QFont(QStringLiteral("Sans Serif"), 13, QFont::Bold));
            painter.drawText(QRect(width() - 255, 112, 225, 25), Qt::AlignRight,
                             QStringLiteral("生命 %1 / 100").arg(std::ceil(local->hp), 0, 'f', 0));
            painter.setPen(QColor("#9ab7bf"));
            painter.setFont(QFont(QStringLiteral("Sans Serif"), 9));
            painter.drawText(QRect(width() - 255, 137, 225, 20), Qt::AlignRight,
                             QStringLiteral("击败 %1 · 命中 %2 · 爆头 %3")
                                 .arg(local->kills)
                                 .arg(local->hits)
                                 .arg(local->headshots));

            painter.setPen(QColor("#f4c878"));
            painter.setFont(QFont(QStringLiteral("Sans Serif"), 12, QFont::Bold));
            if(m_blade){
                painter.drawText(QRect(width()-280,180,260,30),Qt::AlignRight,
                    local->meleeAttacking?QStringLiteral("刀   ·   第 %1 段").arg(local->meleeStage+1):QStringLiteral("刀   ·   就绪"));
            }else{
            painter.drawText(QRect(width() - 390, height() - 51, 370, 24), Qt::AlignRight,
                             QStringLiteral("%1  %2 / %3  ·  备弹 ∞")
                                 .arg(QString::fromUtf8(spec.name))
                                 .arg(magazine.ammo)
                                 .arg(spec.capacity));
            painter.setPen(QColor("#9ab7bf"));
            painter.setFont(QFont(QStringLiteral("Sans Serif"), 9));
            painter.drawText(QRect(width() - 390, height() - 27, 370, 20), Qt::AlignRight,
                             magazine.reloadRemaining > 0
                                 ? QStringLiteral("换弹中 %1 秒").arg(magazine.reloadRemaining, 0, 'f', 1)
                                 : QStringLiteral("发射 %1 · 命中 %2 · 击败 %3")
                                       .arg(local->shots)
                                       .arg(local->hits)
                                       .arg(local->kills));
        }

        }
        const float sightOpacity = fps::visual::aimOverlayOpacity(m_aim.amount());
        if (sightOpacity > .001f) {
            const QPointF center(width() * .5, height() * .5);
            painter.save();
            if (m_selectedWeapon == fps::WeaponKind::Sniper) {
                const qreal radius = std::min(width(), height()) * .36;
                const qreal x0 = center.x() - radius, x1 = center.x() + radius;
                const qreal y0 = center.y() - radius, y1 = center.y() + radius;
                const QColor mask(1, 5, 8, int(std::lround(245 * sightOpacity)));
                painter.fillRect(QRectF(0, 0, width(), y0), mask);
                painter.fillRect(QRectF(0, y1, width(), height() - y1), mask);
                painter.fillRect(QRectF(0, y0, x0, radius * 2), mask);
                painter.fillRect(QRectF(x1, y0, width() - x1, radius * 2), mask);
                const auto arc = [&](double fromDegrees, double toDegrees) {
                    QPolygonF points;
                    constexpr int segments = 24;
                    for (int i = 0; i <= segments; ++i) {
                        const double degrees = fromDegrees + (toDegrees - fromDegrees) * i / segments;
                        const double radians = degrees * 3.14159265358979323846 / 180.;
                        points << center + QPointF(radius * std::cos(radians), radius * std::sin(radians));
                    }
                    return points;
                };
                QPolygonF topLeft;
                topLeft << QPointF(x0, y0) << QPointF(center.x(), y0);
                topLeft << arc(-90, -180) << QPointF(x0, center.y());
                QPolygonF topRight;
                topRight << QPointF(center.x(), y0) << QPointF(x1, y0) << QPointF(x1, center.y());
                topRight << arc(0, -90);
                QPolygonF bottomRight;
                bottomRight << QPointF(x1, center.y()) << QPointF(x1, y1) << QPointF(center.x(), y1);
                bottomRight << arc(90, 0);
                QPolygonF bottomLeft;
                bottomLeft << QPointF(center.x(), y1) << QPointF(x0, y1) << QPointF(x0, center.y());
                bottomLeft << arc(180, 90);
                painter.setPen(Qt::NoPen);
                painter.setBrush(mask);
                painter.drawPolygon(topLeft);
                painter.drawPolygon(topRight);
                painter.drawPolygon(bottomRight);
                painter.drawPolygon(bottomLeft);
                painter.setBrush(Qt::NoBrush);
                painter.setPen(QPen(QColor(12, 18, 18, int(std::lround(230 * sightOpacity))), 1.2));
                painter.drawLine(QPointF(center.x() - radius, center.y()),
                                 QPointF(center.x() + radius, center.y()));
                painter.drawLine(QPointF(center.x(), center.y() - radius),
                                 QPointF(center.x(), center.y() + radius));
            } else {
                // Four cheap edge bands preserve the ADS focus cue without a
                // full-screen radial-gradient raster pass on the software GPU.
                const QColor edge(4, 10, 16, int(std::lround(42 * sightOpacity)));
                painter.fillRect(QRectF(0, 0, width(), 24), edge);
                painter.fillRect(QRectF(0, height() - 24, width(), 24), edge);
                painter.fillRect(QRectF(0, 24, 24, height() - 48), edge);
                painter.fillRect(QRectF(width() - 24, 24, 24, height() - 48), edge);
                if (m_selectedWeapon == fps::WeaponKind::Rifle && !m_rifle.ready()) {
                    // The imported rifle optic is an opaque low-detail solid.
                    // Draw a compact, dark rear aperture after the raise rather
                    // than putting that solid directly in front of the target.
                    const QColor sight(12, 18, 20, int(std::lround(235 * sightOpacity)));
                    painter.setPen(QPen(sight, 3.));
                    painter.setBrush(Qt::NoBrush);
                    painter.drawEllipse(center, 25, 25);
                    painter.drawLine(center + QPointF(-25, 16), center + QPointF(-40, 32));
                    painter.drawLine(center + QPointF(25, 16), center + QPointF(40, 32));
                    painter.drawLine(center + QPointF(0, 8), center + QPointF(0, 25));
                    painter.setPen(QPen(QColor(177, 225, 211,
                                                   int(std::lround(230 * sightOpacity))),
                                        1.));
                    painter.drawEllipse(center, 2.5, 2.5);
                } else {
                    painter.setPen(QPen(QColor(193, 224, 223,
                                                   int(std::lround(210 * sightOpacity))),
                                        1.));
                    for (int sign : {-1, 1}) {
                        painter.drawLine(center + QPointF(sign * 7, 0),
                                         center + QPointF(sign * 15, 0));
                        painter.drawLine(center + QPointF(0, sign * 7),
                                         center + QPointF(0, sign * 15));
                    }
                }
            }
            painter.setPen(QColor(205, 232, 229, int(std::lround(255 * sightOpacity))));
            painter.setFont(QFont(QStringLiteral("Sans Serif"), 9, QFont::Bold));
            painter.drawText(QRectF(center.x() - 150, height() - 86, 300, 22), Qt::AlignCenter,
                             QStringLiteral("%1× 瞄准").arg(
                                 directAimZoom(m_selectedWeapon), 0, 'f', 1));
            painter.restore();
        }

        if(local && m_session.map().supply)tableHud(painter,*local);
        else {
        painter.setPen(QColor("#cee3e7"));
        painter.setFont(QFont(QStringLiteral("Sans Serif"), 9));
        painter.drawText(20, height() - 32,
                         m_selectedWeapon==fps::WeaponKind::Smg
                         ?QStringLiteral("WASD 移动 · 左键双持射击 · 冲锋枪仅腰射 · Alt呼出鼠标 · Esc设置 · P开关DMA外挂")
                         :QStringLiteral("WASD 移动 · 左键射击 · 右键切换瞄准 · Alt呼出鼠标 · Esc设置 · P开关DMA外挂"));
        painter.setPen(QColor("#8ea8b5"));
        painter.drawText(20, height() - 11,
                         (m_remoteTest?QStringLiteral("主机渲染 · 当前角色：%1 · 香橙派显示、键鼠与DMA"):QStringLiteral("本地低延迟模式 · 当前角色：%1 · 四枪模型、独立弹匣和武器参数已启用"))
                             .arg(activeModel().ready() ? displayName(m_characterIndex)
                                                      : QStringLiteral("基础人物")));

        painter.setPen(QColor("#dcebf0"));
        }
        if (m_aim.amount() < .60f) {
            painter.drawLine(width() / 2 - 6, height() / 2, width() / 2 + 6, height() / 2);
            painter.drawLine(width() / 2, height() / 2 - 6, width() / 2, height() / 2 + 6);
        }
        if(local&&!entering())gearHud(painter,*local,m_session.view());hurtHud(painter,local);paintHits(painter);
        if(local && (local->hp<=0 || (m_duelSlot && phase==fps::Phase::Finished)) && (local->hp>0 || fxTime-hurt.death>.35)){
            const QRect box(width()/2-210,height()/2-92,420,184);
            painter.setPen(QColor("#39566b"));painter.setBrush(QColor(8,19,30,240));painter.drawRoundedRect(box,12,12);
            painter.setPen(QColor("#eef7ff"));painter.setFont(QFont(QStringLiteral("Sans Serif"),21,QFont::Bold));
            QString heading=QStringLiteral("你已阵亡");
            QString note=QStringLiteral("%1 秒后重生").arg(int(std::ceil(local->respawn)));
            if(!hurt.killer.isEmpty())note=QStringLiteral("击杀者  %1    ·    ").arg(hurt.killer)+note;
            if(phase==fps::Phase::Finished){
                const auto a=m_session.view().players.find(1),b=m_session.view().players.find(2);
                const auto ka=a==m_session.view().players.end()?0:a->second.kills,kb=b==m_session.view().players.end()?0:b->second.kills;
                heading=ka==kb?QStringLiteral("本轮平局"):QStringLiteral("玩家%1获胜").arg(ka>kb?1:2);
                note=QStringLiteral("%1 : %2    F9 再来一局").arg(ka).arg(kb);
            }
            painter.drawText(box.adjusted(10,26,-10,-90),Qt::AlignCenter,heading);
            painter.setPen(QColor("#93b0c5"));painter.setFont(QFont(QStringLiteral("Sans Serif"),12));painter.drawText(box.adjusted(10,90,-10,-25),Qt::AlignCenter,note);
        }
        if(m_remoteTest){
            QStringList weapons;if(m_session.map().supply){for(int i=1;i<=4;++i)weapons<<slotLabel(i);}else for(std::size_t i=0;i<fps::WeaponCount;++i)weapons<<QString::fromUtf8(fps::weaponSpec(fps::WeaponKind(i)).name);
            if(m_streamPanel.visible)if(auto me=m_session.local()){
                m_streamPanel.incendiary=me->skills[1]=="fire";
                m_streamPanel.flash=me->skills[0]=="flash";
                m_streamPanel.busy=me->primed || me->cast>0 || !me->heldSkill.empty();
            }
            m_streamPanel.paint(painter,width(),height(),m_sensitivity,m_verticalScale,m_fov,weapons,m_session.map().supply?activeSlot()-1:int(m_selectedWeapon),m_characterLabels,m_characterIndex,m_dmaEnabled,m_remoteTest->clientFps,m_remoteTest->clientRtt,m_dmaAllowed);
            m_remoteTest->marker(painter);
        }
        }
        if(m_dmaEnabled && m_dmaAllowed){
            const auto b=advanceBins();
            quint64 peak=1,recent=0;
            for(int i=1;i<=40;i++){
                const auto n=dmaBins[(b+41-i)%41];
                peak=std::max(peak,n);if(i<=4)recent+=n;
            }
            painter.save();painter.setClipping(false);
            painter.translate(width()/2-184,99);
            painter.fillRect(0,0,368,89,QColor(8,21,31,226));
            painter.setFont(QFont("Sans Serif",10,QFont::Bold));
            painter.setPen(recent&&m_dmaActive?QColor("#78f4cd"):QColor("#ffd286"));
            painter.drawText(10,18,QString(qEnvironmentVariable("OSD16_MODE")=="sim"?"SIM   %1 KiB/s    %2":"FPGA DMA   %1 KiB/s    %2").arg(recent*2*sizeof(DmaOverlayFrame)/1024)
                .arg(m_streamPanel.mode?m_streamPanel.label()+(boardFresh()?" · 已锁定目标":m_dmaActive?" · 无目标":" · 等待硬件"):QString(!m_dmaActive?"等待图块":recent?"图块已返回":"暂无新回包")));
            for(int i=1;i<=40;i++){
                int h=int(38*dmaBins[(b+41-i)%41]/peak);
                painter.fillRect(10+(40-i)*8,62-h,6,h,QColor("#62dabc"));
            }
            painter.drawText(333,48,QString::number(peak*32));
            painter.fillRect(10,63,320,1,QColor("#6999a5"));
            painter.setPen(Qt::white);
            painter.drawText(10,81,QString("图 10s · 累计双向   %1 MiB   %2 次").arg(dmaCompleted/128.,0,'f',3).arg(dmaCompleted));
            painter.restore();
        }
        if(m_dmaEnabled && outputWidth==1280 && outputHeight==720 && !entering() && !lobby && m_remoteTest && m_worldVpValid && (m_streamPass||!m_offscreenRender)){
            m_osdTag=(!m_streamPanel.mode || m_streamPanel.together()) && m_dmaActive && lastRaster.isValid() && lastRaster.elapsed()<150 ? m_dmaLastSequence : 0;
            submitDmaOverlay();
            // 48 luminance cells, CRC protected. Reuse the latest confirmed raster for at most 150 ms.
            if(m_osdTag){
                quint64 tag=(quint64(0xb7)<<40)|(quint64(m_osdTag)<<8)|(dmaOverlayCrc32(&m_osdTag,4)&255);
                painter.save();painter.resetTransform();painter.scale(1./devicePixelRatio(),1./devicePixelRatio());painter.setClipping(false);painter.setOpacity(1);
                for(int i=0;i<48;i++)painter.fillRect(i*6,0,6,6,(tag>>(47-i))&1?Qt::white:Qt::black);
                painter.restore();
            }
        }
        painter.setOpacity(1);paintEntry(painter);
        painter.end();
        if(lobby){
            warmedLobby=m_ready&&m_session.haveState();
            paintLobby(outputWidth,outputHeight);
        }
        if(m_remoteTest&&(!m_offscreenRender||m_streamPass)){glBindFramebuffer(GL_FRAMEBUFFER,renderFramebuffer());m_remoteTest->capture(this,width(),height());}

        if(qEnvironmentVariableIsSet("JEEP_CAPTURE")&&introClock.isValid()&&(!m_offscreenRender||m_streamPass)){
            glBindFramebuffer(GL_FRAMEBUFFER,renderFramebuffer());
            QImage snap(outputWidth,outputHeight,QImage::Format_RGBA8888);
            glReadPixels(0,0,outputWidth,outputHeight,GL_RGBA,GL_UNSIGNED_BYTE,snap.bits());
            snap.mirrored().save(QString(qEnvironmentVariable("ENTRY_DIR","drift")+"/%1.jpg").arg(frameNo++,4,10,QChar('0')), "JPG",94);
            if(frameNo>=std::lround(introDuration*qEnvironmentVariableIntValue("JEEP_CAPTURE")) || (qEnvironmentVariableIsSet("JEEP_END") && frameNo>=qEnvironmentVariableIntValue("JEEP_END")))QCoreApplication::quit();
        }
        ++m_displayFrames;
        if (m_displayClock.elapsed() >= 500) {
            m_displayFps = m_displayFrames * 1000. / std::max<qint64>(1, m_displayClock.elapsed());
            m_displayFrames = 0;
            m_displayClock.restart();
        }
        if (m_measuring) {
            ++m_benchmarkFrames;
            m_paintMs.push_back(paint.nsecsElapsed() / 1000000.0);
            if (m_measure.elapsed() >= m_benchmarkSeconds * 1000) {
                report();
                QTimer::singleShot(0, QCoreApplication::instance(), &QCoreApplication::quit);
            }
        } else if (m_benchmarkSeconds > 0 && m_started && m_session.view().phase == fps::Phase::Running &&
                   m_wall.elapsed() >= 1800) {
            m_measuring = true;
            m_measure.start();
            m_lastPaintNs = 0;
        }
    }

    void mousePressEvent(QMouseEvent *event) override {
        if(lobby){if(event->button()==Qt::LeftButton)lobbyPointer(event->position(),true);return;}
        if(entering())return;
        if (!m_captured) {
            const int buttonY = 18;
            const int buttonW = 108;
            const int buttonGap = 10;
            const int buttonX = width() - 3 * buttonW - 2 * buttonGap - 20;
            const QPoint point = event->position().toPoint();
            if (QRect(buttonX, buttonY, buttonW, 42).contains(point)) {
                toggleDmaOverlay();
                return;
            }
            if (QRect(buttonX + buttonW + buttonGap, buttonY, buttonW, 42).contains(point)) {
                m_session.request("ready");
                m_started = false;
                return;
            }
            if (QRect(buttonX + 2 * (buttonW + buttonGap), buttonY, buttonW, 42).contains(point)) {
                close();
                return;
            }
            captureInput();
            return;
        }
        if (!m_localMouse.usesQtEvents()) return; // Native backend owns button edges too.
        if (event->button() == Qt::LeftButton)
            setPrimary(true);
        else if (event->button() == Qt::RightButton)
            alternate();
    }
    void mouseReleaseEvent(QMouseEvent *event) override {
        if(lobby){if(event->button()==Qt::LeftButton)lobbyPointer(event->position(),false);return;}
        if (event->button() == Qt::LeftButton)
            setPrimary(false);
    }
    void mouseMoveEvent(QMouseEvent *event) override {
        if(lobby){if(true)lobbyPointer(event->position(),bool(event->buttons()&Qt::LeftButton));return;}
        if(entering())return;
        if(m_remoteTest || !m_localMouse.usesQtEvents())return;
        if (!m_captured)
            return;
        const QPoint center(width() / 2, height() / 2);
        if (m_warpPending && (event->position().toPoint() - center).manhattanLength() <= 2) {
            m_warpPending = false;
            return;
        }
        const QPointF delta = event->position() - QPointF(center);
        m_yaw += delta.x() * m_sensitivity;
        m_pitch = std::clamp(m_pitch - delta.y() * m_sensitivity * m_verticalScale, -82., 82.);
        warpCenter();
    }
    void keyPressEvent(QKeyEvent *event) override {
        if (event->key() == Qt::Key_F12) {
            close();
            return;
        }
        if(lobby){
            if(event->key()==Qt::Key_Return||event->key()==Qt::Key_Enter)enterGame();
            if(event->key()>=Qt::Key_1&&event->key()<=Qt::Key_5)choosePreview(event->key()-Qt::Key_1);
            return;
        }
        if(entering())return;
        if (event->key() == Qt::Key_Alt || event->key() == Qt::Key_AltGr ||
            event->key() == Qt::Key_F10) {
            if(m_captured || m_localMouse.pending()) releaseInput();
            else if(!m_settingsOpen) captureInput();
            return;
        }
        if (event->key() == Qt::Key_Escape && !event->isAutoRepeat()) {
            openSettings();
            return;
        }
        if((event->key()==Qt::Key_G||event->key()==Qt::Key_V)&&!event->isAutoRepeat()&&m_captured){
            qInfo("THROW_KEY %d",event->key());hot[event->key()==Qt::Key_G]=true;m_aimToggled=false;return;
        }
        if (event->key() == Qt::Key_P && !event->isAutoRepeat()) {
            toggleDmaOverlay();
            return;
        }
        if (event->key() == Qt::Key_F && !event->isAutoRepeat()) {
            m_session.interact();
            return;
        }
        if (event->key() == Qt::Key_F8 && !event->isAutoRepeat()) {
            m_session.request(m_session.view().phase == fps::Phase::Paused ? "resume" : "pause");
            return;
        }
        if (event->key() == Qt::Key_F9 && !event->isAutoRepeat()) {
            releaseInput();
            m_session.request("ready");
            m_started = false;
            return;
        }
        if (event->key() == Qt::Key_F6 && !event->isAutoRepeat() &&
            !m_characterDirectories.isEmpty()) {
            m_pendingCharacterIndex = (m_characterIndex + 1) % m_characterDirectories.size();
            return;
        }
        if (!event->isAutoRepeat() && event->key() >= Qt::Key_1 && event->key() <= Qt::Key_5) {
            const int slot = event->key() - Qt::Key_0;
            if(m_session.map().supply){equip(slot);return;}
            const auto weapon = slot == 3 ? std::optional{fps::WeaponKind::Rifle}
                                          : fps::slotWeapon(slot);
            if (weapon) {
                m_selectedWeapon = *weapon;
                resetPrimary();
                m_aimToggled = false;
                m_aim.reset();
            }
            return;
        }
        if (!event->isAutoRepeat())
            m_keys.insert(event->key());
    }
    void keyReleaseEvent(QKeyEvent *event) override {
        if (!event->isAutoRepeat())
            m_keys.remove(event->key());
    }
    void focusOutEvent(QFocusEvent *event) override {
        if(!m_remoteTest)releaseInput();
        QOpenGLWindow::focusOutEvent(event);
    }

  private:
    QTimer saveDelay;
    bool viewDirty=false;
    void flushSettings(){
        if(!viewDirty)return;
        viewDirty=false;
        saveDelay.stop();saveViewSettings();
        qInfo("VIEW_SAVED sensitivity=%.6f vertical=%.3f fov=%.2f",m_sensitivity,m_verticalScale,m_fov);
    }
    void setStreamSettings(bool visible){
        if(visible && !lobby){
            if(auto me=m_session.local();me && !me->skills[0].empty())choice=me->skills;
        }
        if(!visible && viewDirty)saveDelay.start(50);
        m_streamPanel.visible=visible;
        m_streamPanel.held=false;m_streamPanel.dragging=-1;
        resetPrimary();m_keys.clear();m_remoteRight=false;m_aimToggled=false;
        if(m_remoteTest && m_remoteTest->input)m_remoteTest->input->write(visible?"U 1\n":"U 0\n");
    }
    void saveViewSettings() {
        auto settings = fps::appSettings();
        settings.setValue("mouse/rawSensitivity", m_sensitivity);
        settings.setValue("mouse/verticalScale", m_verticalScale);
        settings.setValue("video/fov", m_fov);
        if(m_dmaAllowed)settings.setValue("board/overlay",bool(m_streamPanel.overlay));
        if(m_dmaAllowed)settings.setValue("board/mode",m_streamPanel.mode);
        if(m_dmaAllowed)settings.setValue("board/zone",m_streamPanel.zone);
        if(m_dmaAllowed)settings.setValue("board/scope",m_streamPanel.scope);
        if(m_dmaAllowed)settings.setValue("board/smooth",m_streamPanel.smooth);
        settings.sync();
    }

    void openSettings() {
        if(m_remoteTest){setStreamSettings(!m_streamPanel.visible);return;}
        if (m_settingsOpen)
            return;
        releaseInput();
        m_settingsOpen = true;

        QDialog dialog;
        dialog.setWindowTitle(QStringLiteral("硅基2027：智械危机 · 设置"));
        dialog.setWindowModality(Qt::ApplicationModal);
        dialog.setWindowFlag(Qt::WindowStaysOnTopHint, true);
        dialog.resize(std::min(720, width() - 40), std::min(560, height() - 40));
        dialog.setStyleSheet(QStringLiteral(
            "QDialog,QWidget{background:#102532;color:#e7f2f3;}"
            "QTabWidget::pane{border:1px solid #426273;}"
            "QTabBar::tab{background:#203b4c;padding:9px 18px;}"
            "QTabBar::tab:selected{background:#2e596b;}"
            "QPushButton,QComboBox,QSpinBox,QDoubleSpinBox{background:#203b4c;"
            "border:1px solid #5f8190;border-radius:4px;padding:6px;}"
            "QSlider::groove:horizontal{height:6px;background:#294857;}"
            "QSlider::handle:horizontal{width:18px;margin:-6px 0;background:#85e0d0;"
            "border-radius:8px;}"));
        auto *layout = new QVBoxLayout(&dialog);
        auto *tabs = new QTabWidget(&dialog);
        layout->addWidget(tabs, 1);

        auto *page = new QWidget(tabs);
        auto *form = new QFormLayout(page);
        form->setFieldGrowthPolicy(QFormLayout::AllNonFixedFieldsGrow);

        auto *weapons = new QComboBox(page);
        if(m_session.map().supply){
            for(int i=1;i<=4;++i)if(slotLabel(i)!=QStringLiteral("空"))weapons->addItem(slotLabel(i),i);
            weapons->setCurrentIndex(weapons->findData(activeSlot()));
            connect(weapons,qOverload<int>(&QComboBox::currentIndexChanged),&dialog,
                    [this,weapons](int i){equip(weapons->itemData(i).toInt());});
        }else{
        for (std::size_t i = 0; i < fps::WeaponCount; ++i)
            weapons->addItem(QString::fromUtf8(fps::weaponSpec(fps::WeaponKind(i)).name));
        weapons->setCurrentIndex(int(m_selectedWeapon));
        connect(weapons, qOverload<int>(&QComboBox::currentIndexChanged), &dialog,
                [this](int index) {
                    if (index < 0 || index >= int(fps::WeaponCount))
                        return;
                    m_selectedWeapon = fps::WeaponKind(index);
                    resetPrimary();
                    m_aimToggled = false;
                    m_aim.reset();
                });

        }
        auto *characters = new QComboBox(page);
        characters->addItems(m_characterLabels);
        characters->setCurrentIndex(std::clamp(m_characterIndex, 0,
                                                std::max(0, characters->count() - 1)));
        characters->setEnabled(characters->count() > 1);
        connect(characters, qOverload<int>(&QComboBox::currentIndexChanged), &dialog,
                [this](int index) {
                    if (index >= 0 && index < m_characterDirectories.size())
                        m_pendingCharacterIndex = index;
                });

        auto *sensitivity = new QDoubleSpinBox(page);
        sensitivity->setDecimals(6);
        sensitivity->setRange(MinSensitivity, MaxSensitivity);
        sensitivity->setSingleStep(.01);
        sensitivity->setSuffix(QStringLiteral(" °/计数"));
        sensitivity->setValue(m_sensitivity);
        sensitivity->setToolTip(QStringLiteral("下限为你当前校准的 0.005990 °/计数。"));
        auto *sensitivitySlider = new QSlider(Qt::Horizontal, page);
        sensitivitySlider->setRange(0, SensitivitySteps);
        sensitivitySlider->setTracking(true);
        sensitivitySlider->setValue(sliderFromSensitivity(m_sensitivity));
        auto *sensitivityRow = new QWidget(page);
        auto *sensitivityLayout = new QHBoxLayout(sensitivityRow);
        sensitivityLayout->setContentsMargins(0, 0, 0, 0);
        sensitivityLayout->addWidget(new QLabel(QStringLiteral("慢"), sensitivityRow));
        sensitivityLayout->addWidget(sensitivitySlider, 1);
        sensitivityLayout->addWidget(new QLabel(QStringLiteral("快"), sensitivityRow));
        sensitivityLayout->addWidget(sensitivity);
        connect(sensitivitySlider, &QSlider::valueChanged, &dialog,
                [this, sensitivity](int step) {
                    m_sensitivity = sensitivityFromSlider(step);
                    const QSignalBlocker blocker(sensitivity);
                    sensitivity->setValue(m_sensitivity);
                    saveViewSettings();
                });
        connect(sensitivity, qOverload<double>(&QDoubleSpinBox::valueChanged), &dialog,
                [this, sensitivitySlider](double value) {
                    m_sensitivity = std::clamp(value, MinSensitivity, MaxSensitivity);
                    const QSignalBlocker blocker(sensitivitySlider);
                    sensitivitySlider->setValue(sliderFromSensitivity(m_sensitivity));
                    saveViewSettings();
                });

        auto *vertical = new QDoubleSpinBox(page);
        vertical->setDecimals(2);
        vertical->setRange(.1, 2.);
        vertical->setSingleStep(.05);
        vertical->setValue(m_verticalScale);
        vertical->setSuffix(QStringLiteral(" ×"));
        connect(vertical, qOverload<double>(&QDoubleSpinBox::valueChanged), &dialog,
                [this](double value) {
                    m_verticalScale = std::clamp(value, .1, 2.);
                    saveViewSettings();
                });

        auto *fov = new QSpinBox(page);
        fov->setRange(55, 100);
        fov->setValue(int(std::lround(m_fov)));
        fov->setSuffix(QStringLiteral("°"));
        connect(fov, qOverload<int>(&QSpinBox::valueChanged), &dialog, [this](int value) {
            m_fov = value;
            saveViewSettings();
        });

        auto *reset = new QPushButton(QStringLiteral("恢复默认视角设置"), page);
        connect(reset, &QPushButton::clicked, &dialog,
                [sensitivity, vertical, fov] {
                    sensitivity->setValue(DefaultSensitivity);
                    vertical->setValue(DefaultVerticalScale);
                    fov->setValue(78);
                });

        form->addRow(QStringLiteral("选择武器"), weapons);
        form->addRow(QStringLiteral("选择角色"), characters);
        form->addRow(QStringLiteral("鼠标灵敏度"), sensitivityRow);
        form->addRow(QStringLiteral("垂直灵敏度"), vertical);
        form->addRow(QStringLiteral("视野角"), fov);
        form->addRow(reset);
        auto *note = new QLabel(QStringLiteral(
            "鼠标灵敏度下限为你当前校准的 0.005990 °/计数。修改会立即生效并保存。"
            "关闭设置后恢复鼠标捕获；也可点击游戏画面重新捕获。"), page);
        note->setWordWrap(true);
        form->addRow(note);
        tabs->addTab(page, QStringLiteral("游戏设置"));

        auto *manual = new QTextBrowser(tabs);
        manual->setHtml(QStringLiteral(
            "<h2>操作说明</h2>"
            "<p><b>WASD</b> 移动，<b>空格</b> 跳跃，<b>左键</b> 射击，"
            "<b>右键</b> 切换瞄准，<b>R</b> 换弹。</p>"
            "<p><b>1/2/3/4</b> 换枪，<b>F6</b> 换角色，<b>P</b> 开关 DMA 外挂，"
            "<b>F8</b> 暂停，<b>F9</b> 重开本轮。</p>"
            "<p><b>Alt</b> 切换鼠标捕获；<b>Esc</b> 呼出鼠标并打开本设置界面。"
            "关闭设置后恢复鼠标捕获；点击游戏画面也可重新捕获。</p>"));
        tabs->addTab(manual, QStringLiteral("操作说明"));

        auto *buttons = new QDialogButtonBox(QDialogButtonBox::Close, &dialog);
        layout->addWidget(buttons);
        connect(buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::accept);
        dialog.adjustSize();
        if (screen()) {
            const QRect area = screen()->availableGeometry();
            dialog.move(area.center() - QPoint(dialog.width() / 2, dialog.height() / 2));
        }
        dialog.exec();
        m_settingsOpen = false;
        requestActivate();
        m_clock.restart();
        QTimer::singleShot(150, this, [this] { if(isActive() && !m_settingsOpen) captureInput(); });
    }

    void toggleDmaOverlay() {
        if(!m_dmaAllowed){qInfo("DMA_DISABLED_BLOCKED slot=%d",m_duelSlot);return;}
        lockResult={};m_dmaEnabled = !m_dmaEnabled;
        dmaBins.fill(0);dmaCompleted=0;dmaBucket=0;dmaClock.start();
        if (!m_dmaEnabled) {
            m_dmaEnemies.clear();
            m_dmaActive = false;
            outstanding.clear();
            m_dmaRx.clear();
            m_dmaSocket.abort();
        } else {
            connectDmaOverlay();
        }
        qInfo("DMA_OVERLAY_TOGGLE enabled=%d", m_dmaEnabled ? 1 : 0);
    }

    void initializeDmaOverlay() {
        if(!m_dmaAllowed)return;
        connect(&m_dmaSocket, &QLocalSocket::readyRead, this, [this] { readDmaOverlay(); });
        connect(&m_dmaSocket, &QLocalSocket::disconnected, this, [this] {
            outstanding.clear();
            m_dmaActive = false;
            m_dmaRx.clear();
        });
        if (m_dmaEnabled)
            connectDmaOverlay();
    }

    void connectDmaOverlay() {
        if(!m_dmaAllowed)return;
        if (m_dmaSocket.state() != QLocalSocket::UnconnectedState)
            return;
        const auto mode=qEnvironmentVariable("OSD16_MODE");
        const auto folder=qEnvironmentVariable("OSD16_LAB_DIR");
        if(!folder.startsWith("/")||folder.contains("/../")||(mode!="sim"&&mode!="hw"))return;
        const auto socketPath=folder+"/"+mode+"/osd16.sock";
        m_dmaSocket.connectToServer(socketPath, QIODevice::ReadWrite);
        m_dmaReconnect.restart();
    }

    void readDmaOverlay() {
        m_dmaRx += m_dmaSocket.readAll();
        while (m_dmaRx.size() >= int(sizeof(DmaOverlayFrame))) {
            DmaOverlayFrame frame{};
            std::memcpy(&frame, m_dmaRx.constData(), sizeof(frame));
            m_dmaRx.remove(0, int(sizeof(frame)));
            if (outstanding.empty() || frame.sequence!=outstanding.front() || !dmaOverlayValid(frame) || frame.enemyCount>19 || frame.status != (qEnvironmentVariable("OSD16_MODE")=="sim" ? 0x53494d31u : 0x48573136u)) {
                qWarning("DMA overlay returned an invalid frame");
                m_dmaSocket.abort();
                outstanding.clear();
                m_dmaActive = false;
                return;
            }
            m_dmaEnemies.clear();
            if(m_streamPanel.together() && reinterpret_cast<const unsigned char*>(&frame)[31]!=1){
                m_dmaActive=false;lockResult={};outstanding.pop_front();continue;
            }
            lockResult={};
            if(m_streamPanel.mode && m_dmaEnabled && pendingTime.elapsed()<110 && qEnvironmentVariable("OSD16_MODE")=="hw")
                lockResult.decode(frame,m_streamPanel.mode);
            if(frame.sequence%120==0)
                qInfo("ASSIST_ACK mode=%d overlay=%d seq=%u count=%u kind=%d id=%u",m_streamPanel.mode,int(m_streamPanel.together()),frame.sequence,frame.enemyCount,lockResult.kind,lockResult.id);
            m_osdCount=frame.enemyCount;
            m_dmaLastSequence = frame.sequence;lastRaster.restart();
            if(m_dmaEnabled){++dmaCompleted; dmaBins[advanceBins()%41]+=1+int(m_streamPanel.together())+(m_streamPanel.mode && frame.enemyCount);}
            outstanding.pop_front();
            pendingTime.restart();
            m_dmaActive = m_dmaEnabled;
            if(m_remoteTest && (frame.sequence==1 || frame.sequence%120==0))
                qInfo("REMOTE_DMA_OK sequence=%u targets=%u status=%u",frame.sequence,frame.enemyCount,frame.status);
        }
    }

    void submitDmaOverlay() {
        if (!m_dmaAllowed || !m_dmaEnabled || !m_session.haveState())
            return;
        if (m_dmaSocket.state() != QLocalSocket::ConnectedState) {
            if (m_dmaReconnect.elapsed() >= 1000)
                connectDmaOverlay();
            return;
        }
        if(!outstanding.empty()){
            if(pendingTime.isValid()&&pendingTime.elapsed()>(qEnvironmentVariable("OSD16_MODE")=="sim"?10000:1200)){
                m_dmaSocket.abort();outstanding.clear();m_dmaActive=false;m_dmaRx.clear();
            }
            return;
        }

        DmaOverlayFrame frame{};
        if(!++m_dmaSequence)++m_dmaSequence;frame.sequence=m_dmaSequence;
        auto *raw=reinterpret_cast<unsigned char*>(&frame);
        auto put=[&](int off,auto value){std::memcpy(raw+off,&value,sizeof(value));};
        put(20,0x344e4946u);
        put(24,0u); // Free-for-all game. Self flag is part of each record.
        const int mode=m_streamPanel.mode;
        int zone=mode==2?1:m_streamPanel.zone==2?randomZone:m_streamPanel.zone;
        if(mode){
            raw[28]=mode;raw[29]=m_streamPanel.scope;raw[30]=zone;
            boardaim::position(raw+48,m_eye);
        }
        raw[31]=m_streamPanel.together();
        if(!mode || raw[31])std::memcpy(raw+736,occupancy.data(),occupancy.size());
        auto modelOf=[&](int index){
        const auto label=m_characterLabels.value(index);
        const uint8_t model=label.startsWith("Claude")?2:label.startsWith("Deepseek")?1:0;
        return model;};
        auto q=[](double v,double scale){return int16_t(std::clamp(std::round(v*scale),-32768.,32767.));};
        for(int i=0;i<3;i++){
            auto row=m_worldVp.row(i==2?3:i);
            int off=(i+1)*32;
            for(int k=0;k<3;k++)put(off+2*k,q(row[k],4096));
            put(off+8,int32_t(std::round(row[3]*262144.)));
        }
        auto add=[&](unsigned type,unsigned id,double hp,bool self,fps::Vec3 point,fps::Vec3 size,int index=-1,fps::Vec3 base={}){
            if(frame.enemyCount>=19)return;
            const int off=32*(4+frame.enemyCount++);
            put(off,type|(boardaim::healthByte(hp)<<8)|(unsigned(self)<<16));
            put(off+4,id);
            if(type==1||type==2){
                if(mode)boardaim::position(raw+off+20,point);
                if(raw[31])point=base;
                if(!mode || raw[31])point.y+=1;
            }
            put(off+8,q(point.x,64));put(off+10,q(point.y,64));put(off+12,q(point.z,64));
            if(type==1 || type==2){
                put(off+14,modelOf(index));
                auto clip=m_worldVp*QVector4D(qv(point),1);
                put(off+16,uint16_t(std::clamp(std::round(tilePixels(clip.w())*256.f/208),1.f,4096.f)));
                return;
            }
            put(off+16,q(size.x,64));put(off+18,q(size.y,64));put(off+20,q(size.z,64));
        };
        auto peerCatalogPath=[&](const fps::Player &a){
            auto it=peerCatalog.find(QString::fromStdString(a.appearance));
            return it==peerCatalog.end()?QString():it->second;
        };
        auto *me=m_session.local();
        for(auto &[id,a]:m_session.view().players)
            add(2,id,a.hp,!me||id==me->id,mode?fps::playerHitboxes(a)[zone].box.center:a.position,{.6,1.82,.6},m_characterDirectories.indexOf(peerCatalogPath(a)),a.position);
        for(auto &a:m_session.view().targets)
            add(1,a.id,a.hp,mode&&m_session.map().duel,mode?fps::targetHitboxes(a.position)[zone].box.center:a.position,{.6,1.82,.6},m_characterIndex,a.position);
        unsigned i=0;
        for(auto &wall:m_session.map().walls){
            if(frame.enemyCount>=19)break;
            add(3,i++,1,false,wall.center,wall.size);
        }

        dmaOverlaySeal(frame);
        const auto written = m_dmaSocket.write(reinterpret_cast<const char *>(&frame), sizeof(frame));
        if (written == qint64(sizeof(frame))) {
            /* Tag only a completed hardware raster, never a pending DMA. */
            if(outstanding.empty())pendingTime.start();
            outstanding.push_back(frame.sequence);
            m_dmaSocket.flush();
            m_dmaSubmittedEnemies = int(frame.enemyCount);
        } else {
            qWarning("DMA overlay socket rejected a complete frame");
            m_dmaSocket.abort();
        }
    }

    bool wallOccludes(fps::Vec3 feet) const {
        const auto blocked = [&](fps::Vec3 point) {
            const auto delta = point - m_eye;
            const auto distance = delta.length();
            if (distance <= .01)
                return false;
            for (const auto &wall : m_session.map().walls)
                if (auto hit = fps::rayBox(m_eye, fps::unit(delta), wall, distance);
                    hit && *hit < distance - .05)
                    return true;
            return false;
        };
        return blocked(feet + fps::Vec3{0, .45, 0}) &&
               blocked(feet + fps::Vec3{0, 1.05, 0}) &&
               blocked(feet + fps::Vec3{0, 1.68, 0});
    }

    void updateViewMuzzleScreen(const QMatrix4x4 &projection, const QMatrix4x4 &gun, int hand=0) {
        const QVector3D localMuzzle =
            m_selectedWeapon == fps::WeaponKind::Rifle && m_rifle.ready()
                ? m_rifle.muzzle
                : fps::visual::weaponMuzzle(m_selectedWeapon);
        // The asset socket sits on the front face of the muzzle. Move a few
        // centimetres along the barrel's -Z axis so the projectile is born in
        // the visible centre of the bore instead of behind the muzzle cap.
        const QVector3D boreCentre = localMuzzle + QVector3D(0.f, 0.f, -.055f);
        const QVector4D clip = projection * gun * QVector4D(boreCentre, 1.f);
        if (clip.w() <= .001f)
            return;
        const QVector3D ndc = clip.toVector3DAffine();
        const QPointF point((ndc.x() + 1.f) * width() * .5f,
                            (1.f - ndc.y()) * height() * .5f);
        if (!std::isfinite(point.x()) || !std::isfinite(point.y()) ||
            point.x() < -width() * .25 || point.x() > width() * 1.25 ||
            point.y() < -height() * .25 || point.y() > height() * 1.25)
            return;
        if(hand==0)m_viewMuzzleScreen = point;
        m_dualMuzzleScreens[hand]=point;m_dualMuzzleReady[hand]=true;
        m_viewMuzzleValid = true;
    }

    QPointF projectDmaPoint(fps::Vec3 point, bool &ok) const {
        const auto clip = m_worldVp * QVector4D(qv(point), 1.f);
        if (!m_worldVpValid || clip.w() <= .01f) {
            ok = false;
            return {};
        }
        const auto ndc = clip.toVector3DAffine();
        ok = ndc.z() >= -1.2f && ndc.z() <= 1.2f;
        return {(ndc.x() + 1.f) * width() * .5f, (1.f - ndc.y()) * height() * .5f};
    }

    void paintProjectileEffects(QPainter &painter) {
        if (!m_worldVpValid || !m_session.haveState() || !m_viewMuzzleValid ||
            m_shotEffects.events().empty()) return;
        painter.save();
        painter.setRenderHint(QPainter::Antialiasing, true);
        painter.setClipRect(QRect(0, 92, width(), std::max(0, height() - 150)));
        painter.setPen(Qt::NoPen);
        const double now = m_lastPaintNs * 1e-9;
        const QPointF destination(width()*.5,height()*.5);
        for (const auto &shot : m_shotEffects.events()) {
            if (shot.start > now) continue;
            const int hand = m_dualActive ? shot.hand : 0;
            const auto origin = m_dualMuzzleReady[hand] ? m_dualMuzzleScreens[hand] : m_viewMuzzleScreen;
            const auto delta = destination-origin;
            const double progress=shot.progress(now);
            // Linear travel. One gradient with a single bright centre, no
            // second stationary flash or separate tip at the front.
            const QPointF centre=origin+delta*(.04+.93*progress);
            painter.save();
            painter.translate(centre);
            painter.rotate(std::atan2(delta.y(),delta.x()) * (180./fps::Pi));
            painter.scale(std::clamp(height()/900.,.8,1.6),std::clamp(height()/900.,.8,1.6));
            painter.scale(1.75,1.);
            QRadialGradient glow(0.,0.,4.);
            glow.setColorAt(0.,QColor(255,255,227));
            glow.setColorAt(.40,QColor(255,234,130));
            glow.setColorAt(.75,QColor(255,139,36,178));
            glow.setColorAt(1.,QColor(255,90,12,0));
            painter.setBrush(glow);
            painter.drawEllipse(QPointF(),4.,4.);
            painter.restore();
        }
        painter.restore();
    }

    QElapsedTimer pendingTime;
    QElapsedTimer lastRaster;
    int m_osdCount=0;
    QElapsedTimer dmaClock;
    std::array<quint64,41> dmaBins{};
    quint64 dmaCompleted=0;
    qint64 dmaBucket=0;
    qint64 advanceBins(){
        if(!dmaClock.isValid())dmaClock.start();
        const auto b=dmaClock.elapsed()/250;
        if(b-dmaBucket>40){dmaBins.fill(0);dmaBucket=b;}
        while(dmaBucket<b)dmaBins[++dmaBucket%41]=0;
        return b;
    }
    void paintDmaOverlay(QPainter &painter) {
        painter.save();
        painter.setRenderHint(QPainter::Antialiasing, true);
        if (m_dmaActive && m_worldVpValid)
            painter.setClipRect(QRect(0, 92, width(), std::max(0, height() - 150)));
        painter.setClipping(false);painter.setPen(Qt::white);
        painter.drawText(QRect(width()-440,65,420,22),Qt::AlignRight,
            !m_dmaEnabled?"P  OSD OFF":m_dmaActive?QString("OSD %1 · %2 targets").arg(qEnvironmentVariable("OSD16_MODE").toUpper()).arg(m_osdCount):"OSD · waiting");
        painter.restore();
    }

    void rebuild() {
        fps::visual::Mesh all;
        auto add = [&](const QString &name, const fps::visual::Mesh &mesh) {
            m_ranges[name] = {int(all.size()), int(mesh.size())};
            if(name=="scene" || name=="district_house" || name.startsWith("field_")) {
                std::map<std::tuple<int,int,int>,fps::visual::Mesh> cells;
                for(size_t i=0;i+2<mesh.size();i+=3) {
                    QVector3D c;
                    for(int j=0;j<3;++j)c+=QVector3D(mesh[i+j].position[0],mesh[i+j].position[1],mesh[i+j].position[2]);
                    c/=3;
                    auto &cell=cells[{int(std::floor(c.x()/12)),int(std::floor(c.y()/12)),int(std::floor(c.z()/12))}];
                    cell.insert(cell.end(),mesh.begin()+i,mesh.begin()+i+3);
                }
                auto &ranges=m_spatialRanges[name];ranges.clear();
                for(const auto &entry:cells) {
                    QVector3D lo(1e9,1e9,1e9),hi(-1e9,-1e9,-1e9);
                    for(const auto &v:entry.second)for(int a=0;a<3;++a){lo[a]=std::min(lo[a],v.position[a]);hi[a]=std::max(hi[a],v.position[a]);}
                    ranges.push_back({{int(all.size()),int(entry.second.size())},(lo+hi)*.5f,(hi-lo)*.5f});
                    all.insert(all.end(),entry.second.begin(),entry.second.end());
                }
            } else all.insert(all.end(), mesh.begin(), mesh.end());
        };
        fps::visual::Mesh scene, door;
        QString sceneError;
        QString scenePath = qEnvironmentVariable("FPS_DIRECT_SCENE_MESH").trimmed();
        if (scenePath.isEmpty())
            scenePath = QStringLiteral("/home/openEuler/fps-board-perf-v329/scenes/industrial_outpost_v1.bfs");
        if (fps::visual::loadSceneMesh(scenePath, scene, door, &sceneError)) {
            add("scene", scene);
            add("industrial_door", door);
            qInfo().noquote() << "Direct scene:" << scenePath << scene.size() / 3 << "triangles";
            QString housesPath=scenePath;
            if (housesPath.endsWith(".bfs"))
                housesPath.chop(4);
            housesPath += QStringLiteral(".houses.bfs");
            fps::visual::Mesh houses,unusedDoor;
            if (!fps::visual::loadSceneMesh(housesPath,houses,unusedDoor,&sceneError))
                qFatal("District house mesh missing: %s",qPrintable(sceneError));
            add("district_house",houses);
            qInfo() << "District shared house triangles:" << houses.size()/3;
            QString fieldPrefix=scenePath;fieldPrefix.chop(4);fieldPrefix=qEnvironmentVariable("FPS_JEEP_PREFIX",QCoreApplication::applicationDirPath()+"/turn");
            if(!introLoaded && !m_benchmarkSeconds && qEnvironmentVariableIntValue("FPS_DIRECT_LONG_MAP") &&
               !m_districtPreview && !qEnvironmentVariableIntValue("FPS_DIRECT_INSPECT_REAR") &&
               !qEnvironmentVariableIntValue("FPS_SKIP_ENTRY")){
                introLoaded=true;
                if(!m_duelSlot){m_yaw=fps::gateYaw(-1);m_pitch=-1.3;}
            }
            for(const auto suffix:{"field","fieldlod","fieldglass","wheel0","wheel1","wheel2","wheel3"}){
                const QString file=fieldPrefix+"."+suffix+".bfs";
                if(!QFileInfo::exists(file))continue;
                fps::visual::Mesh mesh,unused;
                if(!fps::visual::loadSceneMesh(file,mesh,unused,&sceneError))qFatal("FIELD_MESH_ERROR");
                const QString name=QString(suffix).startsWith("wheel")?"field_"+QString(suffix):QString(suffix)=="field"?"field_near":QString(suffix)=="fieldlod"?"field_far":"field_glass";
                add(name,mesh);qInfo()<<"FIELD_MESH_READY"<<name<<mesh.size()/3;
            }
        } else {
            qWarning().noquote() << "Direct scene load failed, using procedural fallback:" << sceneError;
            add("scene", fps::visual::scenery(m_session.map()));
        }
        for(auto &spec:fps::defaultSkills())add("gear_"+QString::fromStdString(spec.id),shell(spec.id));add("sphere",fps::visual::sphere());add("soldier", fps::visual::soldierLow());
        add("soldier_lod",fps::visual::soldier());
        fps::visual::Mesh shadow;
        for(int i=0;i<24;++i){
            const float a=float(i)*6.2831853f/24,b=float(i+1)*6.2831853f/24;
            shadow.push_back({{0,.012f,0},{0,1,0},{.24f,.24f,.24f}});
            shadow.push_back({{std::cos(b),.012f,std::sin(b)},{0,1,0},{0,0,0}});
            shadow.push_back({{std::cos(a),.012f,std::sin(a)},{0,1,0},{0,0,0}});
        }
        add("contact_shadow",shadow);
        add("cube", fps::visual::cube());
        add("supply_table",supplyTable());
        add("fallback_glove",fps::visual::meleeGlove());
        QFile art(":/data/loadout/equipped.bin");
        using V=fps::visual::Vertex;
        static_assert(sizeof(V)==56);
        if(!art.open(QFile::ReadOnly) || art.size()%int(3*sizeof(V)) || art.size()<168)
            qFatal("Equipment resource missing");
        fps::visual::Mesh equipped(art.size()/sizeof(V));
        if(art.read(reinterpret_cast<char*>(equipped.data()),art.size())!=art.size())
            qFatal("Invalid equipment resource");
        add("equipped",equipped);
        add("cylinder", fps::visual::cylinder());
        for (std::size_t i = 0; i < fps::WeaponCount; ++i) {
            const auto kind = fps::WeaponKind(i);
            const auto *custom = kind == fps::WeaponKind::Rifle && m_rifle.ready()
                                     ? &m_rifle.mesh
                                     : nullptr;
            auto withHands = custom ? *custom : fps::visual::weapon(kind, false);
            fitDisplay(kind,withHands);
            fps::visual::append(withHands, fps::visual::weaponHands(kind), QMatrix4x4{});
            add(weaponMeshName(kind), withHands);
            add(bareWeaponMeshName(kind), custom ? *custom : fps::visual::weapon(kind, false));
            add(characterFillMeshName(kind), fps::visual::weaponCharacterFill(kind));
        }
        if (m_rifle.ready()) {
            for (const auto &part : m_rifle.parts)
                add(QStringLiteral("rifle_") + part.name,
                    fps::visual::Mesh(m_rifle.mesh.begin() + part.first,
                                      m_rifle.mesh.begin() + part.first + part.count));
            add("rifle_hands", fps::visual::weaponHands(fps::WeaponKind::Rifle));
        }
        m_buffer.create();
        m_vao.create();
        m_vao.bind();
        m_buffer.bind();
        m_buffer.setUsagePattern(QOpenGLBuffer::StaticDraw);
        if (all.size() > size_t(std::numeric_limits<int>::max()) / sizeof(fps::visual::Vertex))
            qFatal("Scene exceeds the signed byte range of QOpenGLBuffer");
        m_buffer.allocate(all.data(), int(all.size() * sizeof(fps::visual::Vertex)));
        glEnableVertexAttribArray(0);
        glVertexAttribPointer(0, 3, GL_FLOAT, GL_FALSE, sizeof(fps::visual::Vertex),
                              reinterpret_cast<void *>(offsetof(fps::visual::Vertex, position)));
        glEnableVertexAttribArray(1);
        glVertexAttribPointer(1, 3, GL_FLOAT, GL_FALSE, sizeof(fps::visual::Vertex),
                              reinterpret_cast<void *>(offsetof(fps::visual::Vertex, normal)));
        glEnableVertexAttribArray(2);
        glVertexAttribPointer(2, 3, GL_FLOAT, GL_FALSE, sizeof(fps::visual::Vertex),
                              reinterpret_cast<void *>(offsetof(fps::visual::Vertex, color)));
        glEnableVertexAttribArray(3);glVertexAttribPointer(3,2,GL_FLOAT,GL_FALSE,sizeof(fps::visual::Vertex),reinterpret_cast<void*>(offsetof(fps::visual::Vertex,uv)));
        glEnableVertexAttribArray(4);glVertexAttribPointer(4,3,GL_FLOAT,GL_FALSE,sizeof(fps::visual::Vertex),reinterpret_cast<void*>(offsetof(fps::visual::Vertex,surface)));
        m_vao.release();
        m_buffer.release();
        m_ready = true;
        m_displayClock.start();
    }

    void initializeRifle() {
        QString path = qEnvironmentVariable("FPS_DIRECT_RIFLE_DIR").trimmed();
        if (path.isEmpty())
            path = QStringLiteral("/home/openEuler/fps-board-perf-v327/weapons/honeybadger");
        if (!m_rifle.load(path))
            qWarning().noquote() << "Direct rifle load failed, using basic rifle:" << m_rifle.error;
        else
            qInfo().noquote() << "Direct rifle:" << m_rifle.name;
    }

    void drawViewWeapon(fps::WeaponKind kind, const QMatrix4x4 &model, bool hands,
                        float reloadProgress, float recoil) {
        if (kind != fps::WeaponKind::Rifle || !m_rifle.ready()) {
            // The pack declares whether it supplies complete first-person arms.
            // Drawing the legacy cover over complete sleeves produces detached rods.
            if (!hands && activeModel().asset().needsLegacyArmFill(kind))
                draw(characterFillMeshName(kind), model, {1.f, 1.f, 1.f});
            draw(hands ? weaponMeshName(kind) : bareWeaponMeshName(kind), model,
                 {1.f, 1.f, 1.f});
            return;
        }
        for (const auto &part : m_rifle.parts)
            draw(QStringLiteral("rifle_") + part.name,
                 model * fps::visual::weaponPartPose(part.name, reloadProgress, recoil),
                 {1.f, 1.f, 1.f});
        if (hands)
            draw("rifle_hands", model, {1.f, 1.f, 1.f});
    }

    void initializeCharacterLibrary() {
        releaseRoster();m_characterLabels.clear();m_characterDirectories.clear();peerCatalog.clear();
        QString root = qEnvironmentVariable("FPS_DIRECT_CHARACTER_ROOT").trimmed();
        if (root.isEmpty())
            root = QStringLiteral("/home/openEuler/fps-board-perf-v326/characters");
        const QDir directory(root);
        QStringList names{QStringLiteral("南宫"), QStringLiteral("真珠")};
        for (const auto &entry : directory.entryList(QDir::Dirs | QDir::NoDotAndDotDot, QDir::Name))
            if (!names.contains(entry)) names.push_back(entry);
        for (const auto &name : names) {
            if(name==QStringLiteral("鲸尾女仆") || name==QStringLiteral("克拉蕾"))continue;
            const auto path = directory.filePath(name);
            if (QFileInfo::exists(QDir(path).filePath(QStringLiteral("character.glb"))) &&
                QFileInfo::exists(QDir(path).filePath(QStringLiteral("character.json")))) {
                m_characterDirectories.push_back(QDir(path).absolutePath());
                m_characterLabels.push_back(name == QStringLiteral("南宫")
                                                ? QStringLiteral("南宫羽")
                                                : name);
            }
        }
        if (m_characterDirectories.isEmpty()) {
            activeModel().useBasic();
            return;
        }
        bool ok = false;
        const int requested = qEnvironmentVariableIntValue("FPS_DIRECT_CHARACTER_INDEX", &ok);
        const int last = int(m_characterDirectories.size()) - 1;
        const auto preferred = qEnvironmentVariable("FPS_DIRECT_CHARACTER_NAME").trimmed();
        int named=m_characterLabels.indexOf(preferred=="鲸尾女仆" ? QStringLiteral("鲸尾女仆可爱版") : preferred);
        for(auto &label:m_characterLabels){
            if(label=="紫发龙翼礼裙")label="Chat GPT";
            else if(label=="橙发菊花女仆_冷脸萌")label="Claude";
            else if(label=="鲸尾女仆可爱版")label="Deepseek";
        }
        for(auto &[id,path]:fps::visual::characterLibrary({root}))
            if(m_characterDirectories.contains(path))peerCatalog[id]=path;
        if(named<0)named=m_characterLabels.indexOf(preferred);
        m_characterIndex=named>=0?named:(ok?std::clamp(requested,0,last):0);
        beginPreload();
    }

    struct Prepared {
        fps::visual::CharacterAsset full,lod;
        bool ok=false,hasLod=false;
    };
// The GL context owns one immutable resource pair per playable identity.
    // Preview, local view and peer draw calls select those same objects.
    struct RosterEntry {
        fps::visual::CharacterRenderer full,lod;
    };
    std::vector<std::unique_ptr<RosterEntry>> roster;
    std::vector<std::future<Prepared>> decoding;
    RosterEntry emptyEntry;
    RosterEntry& currentEntry(){
        return m_characterIndex>=0 && size_t(m_characterIndex)<roster.size() ? *roster[m_characterIndex] : emptyEntry;
    }
    fps::visual::CharacterRenderer& activeModel(){return currentEntry().full;}
    const fps::visual::CharacterRenderer& activeModel() const {
        return m_characterIndex>=0 && size_t(m_characterIndex)<roster.size() ? roster[m_characterIndex]->full : emptyEntry.full;
    }
    RosterEntry *appearance(const QString &id){
        if(!id.isEmpty())for(auto &entry:roster)
            if(entry->full.ready() && entry->full.asset().assetId==id)return entry.get();
        return nullptr;
    }
    QElapsedTimer preloadTime,previewLatency;
    QString previewError,peerIdentity;
    static std::future<Prepared> readModel(QString path){
        return std::async(std::launch::async,[path]{
            Prepared job;
            job.ok=job.full.load(path);
            const auto lod=QDir(path).filePath("lod");
            if(job.ok && !job.full.name.startsWith("鲸尾女仆可爱版") &&
               !job.full.name.startsWith("橙发菊花女仆") &&
               QFileInfo::exists(QDir(lod).filePath("character.json")))
                job.hasLod=job.lod.load(lod);
            return job;
        });
    }
    void beginPreload(){
        preloadTime.start();
        for(auto &path:m_characterDirectories){
            roster.emplace_back(std::make_unique<RosterEntry>());
            decoding.emplace_back(readModel(path));
        }
    }
    bool finishModel(int i){
        auto &entry=*roster.at(i);
        if(entry.full.ready())return true;
        if(!decoding.at(i).valid())return false;
        auto data=decoding[i].get();
        QElapsedTimer upload;upload.start();
        if(!data.ok||!entry.full.upload(std::move(data.full))){
            qWarning()<<"PRELOAD_FAILED"<<displayName(i)<<data.full.error<<entry.full.status();
            return false;
        }
        if(data.hasLod && !entry.lod.upload(std::move(data.lod)))
            qWarning()<<"LOD fallback to full model"<<displayName(i);
        qInfo().noquote()<<"PRELOAD_OK"<<displayName(i)<<"upload_ms"<<upload.elapsed();
        return true;
    }
    void finishPreload(){
        // This runs once on the context thread, before connecting to the match.
        int first=-1,n=0;
        for(int i=0;i<int(roster.size());++i){
            if(finishModel(i)){if(first<0)first=i;++n;}
        }
        if(!activeModel().ready()&&first>=0)m_characterIndex=first;
        if(activeModel().ready())m_session.setAppearance(activeModel().asset().assetId);
        qInfo()<<"PRELOAD_FINISHED ready"<<n<<"of"<<int(roster.size())<<"elapsed_ms"<<preloadTime.elapsed();
    }
    void releaseRoster(){
        for(auto &p:roster){p->lod.destroy();p->full.destroy();}
        roster.clear();decoding.clear();peerIdentity.clear();
    }
    void pollPeer(){
        if(!m_session.haveState())return;
        QString wanted;
        for(auto &[id,a]:m_session.view().players)
            if(id!=m_session.playerId()){wanted=QString::fromStdString(a.appearance);break;}
        if(wanted==peerIdentity)return;
        peerIdentity=wanted;
        if(auto *entry=appearance(wanted))
            qInfo()<<"PEER_READY"<<m_session.playerId()<<entry->full.asset().name<<wanted<<"cached";
    }
    void pollCharacterLoad(){
        const int i=m_pendingCharacterIndex;
        if(i<0||i>=int(roster.size()))return;
        const bool hit=roster[i]->full.ready();
        if(!hit){
            // A corrupt or missing pack cannot spoil selection of the other two.
            // Retry only the explicitly requested failed asset, off the GUI thread.
            auto &f=decoding[i];
            if(!f.valid())f=readModel(m_characterDirectories[i]);
            if(f.wait_for(std::chrono::milliseconds(0))!=std::future_status::ready)return;
            if(!finishModel(i)){
                previewError="加载失败，请重新选择";
                qWarning()<<"CHARACTER_LOAD_FAILED"<<displayName(i);
                loadingPreview=false;m_pendingCharacterIndex=-1;backdropKey.clear();return;
            }
        }
        m_characterIndex=i;
        m_session.setAppearance(activeModel().asset().assetId);
        previewError.clear();loadingPreview=false;m_pendingCharacterIndex=-1;backdropKey.clear();
        qInfo()<<"CHARACTER_SWAP"<<displayName(i)<<"cache_hit"<<int(hit);
    }

    #include "peer.inc"
    // Render and select with the same slot mapping, including both settings panels.
    bool m_blade=false;
    fps::Id m_inventorySpawn=0;
    int m_claimed=0;
    QString slotLabel(int slot) const {
        if(slot==3)return QStringLiteral("刀");
        if(slot==4)return QStringLiteral("手枪");
        auto p=m_session.local();
        if(!p || slot<1 || slot>2)return QStringLiteral("空");
        auto kind=p->primary[slot-1];
        return kind==fps::WeaponKind::Count?QStringLiteral("空"):QString::fromUtf8(fps::weaponSpec(kind).name);
    }
    int activeSlot() const {
        if(m_blade)return 3;
        if(m_selectedWeapon==fps::WeaponKind::Pistol)return 4;
        auto p=m_session.local();
        return p && p->primary[0]==m_selectedWeapon?1:2;
    }
    void equip(int slot){
        if(slot<1 || slot>4)return;
        auto p=m_session.local();
        if(slot<=2){
            if(!p || p->primary[slot-1]==fps::WeaponKind::Count)return;
            m_selectedWeapon=p->primary[slot-1];
        }else if(slot==4)m_selectedWeapon=fps::WeaponKind::Pistol;
        m_blade=slot==3;
        resetPrimary();m_aimToggled=false;m_aim.reset();m_dualActive=false;
        m_viewMuzzleValid=false;
    }
    void syncLoadout(){
        auto p=m_session.local();
        if(!p || !m_session.map().supply)return;
        int count=int(p->primary[0]!=fps::WeaponKind::Count)+int(p->primary[1]!=fps::WeaponKind::Count);
        if(m_inventorySpawn!=p->spawnSerial || !p->owns(m_selectedWeapon) || count<m_claimed){
            m_inventorySpawn=p->spawnSerial;
            m_selectedWeapon=p->weapon;
            equip(p->melee?3:activeSlotForGun(*p));
        }else if(count>m_claimed)equip(count);
        m_claimed=count;
    }
    int activeSlotForGun(const fps::Player &p) const {
        return p.weapon==fps::WeaponKind::Pistol?4:p.primary[0]==p.weapon?1:2;
    }
    void tableHud(QPainter &painter,const fps::Player &p){
        const auto &map=m_session.map();
        if(!map.supply || p.hp<=0)return;
        painter.save();
        painter.setFont(QFont("Sans Serif",10,QFont::Bold));
        int w=std::min(111,width()/5);
        for(int i=1;i<=4;++i){
            QRect chip(18+(w+5)*(i-1),103,w,25);
            const bool active=i==activeSlot();
            painter.fillRect(chip,active?QColor("#83e5d6"):QColor("#243745"));
            painter.setPen(active?QColor("#11232c"):QColor("#e0edf0"));
            painter.drawText(chip,Qt::AlignCenter,QString("%1   %2").arg(i).arg(slotLabel(i)));
        }
        painter.setFont(QFont("Sans Serif",9));
        painter.setPen(QColor("#b5c9d0"));
        painter.drawText(19,148,QStringLiteral("F 拾取 / 开门    1–4 切换    左键%1    Alt 释放鼠标    Esc 设置")
                         .arg(m_blade?QStringLiteral("挥刀"):QStringLiteral("射击")));
        const auto focus=fps::tableFocus(map,p.position,m_yaw,m_pitch);
        if(m_blade && focus.pick<0){painter.restore();return;}
        for(size_t j=map.walls.size()-map.spawns.size();j<map.walls.size();++j){
            const auto &box=map.walls[j];
            if((p.position-box.center).length()>4.8)continue;
            for(int i=0;i<3;++i){
                bool ok=false;
                QPointF point=projectDmaPoint(fps::tablePoint(box,i)+fps::Vec3{0,.25,0},ok);
                if(!ok || point.y()>height()-86 || point.y()<100)continue;
                const auto k=fps::TableOrder[i];
                bool focusHere=focus.table==int(j)&&focus.pick==i;
                QRectF tag(point.x()-38,point.y()-12,76,24);
                painter.fillRect(tag,focusHere?QColor("#85ebd4"):QColor(13,29,39,220));
                painter.setPen(focusHere?QColor("#0b222a"):QColor("#e8f3f3"));
                painter.drawText(tag,Qt::AlignCenter,QString::fromUtf8(fps::weaponSpec(k).name)+(p.owns(k)?" ✓":""));
            }
        }
        if(focus.pick>=0){
            auto k=fps::TableOrder[focus.pick];
            const QString name=QString::fromUtf8(fps::weaponSpec(k).name);
            const QString prompt=p.owns(k)?QStringLiteral("已装备 · %1").arg(name):m_claimed==2?
                QStringLiteral("主武器栏已满 · %1").arg(name):QStringLiteral("[ F ]  拾取 %1  →  %2 号位").arg(name).arg(m_claimed+1);
            QRect line(width()/2-132,height()-112,264,31);
            painter.fillRect(line,QColor(8,23,31,222));
            painter.setPen(QColor("#8ff2d6"));
            painter.drawText(line,Qt::AlignCenter,prompt);
        }
        painter.restore();
    }
    fps::visual::MeleeGesture gestureFor(const fps::Player &p) const {
        return fps::visual::creedGesture(p.meleeStage,p.meleeTime,p.melee &&
            (p.meleeAttacking || (p.meleeStage==1 && p.meleeSerial && p.meleeTime>=fps::meleeDuration(1))),
            p.meleeEntryLift);
    }
    QOpenGLVertexArrayObject gripVao;
    QOpenGLBuffer gripBuffer{QOpenGLBuffer::VertexBuffer};
    fps::visual::Mesh skinMesh;
    template<class Bind>
    void fingers(const fps::Player &p,const QMatrix4x4 &model,const fps::visual::JointPalette &bones,
                 const Bind &j,const QMatrix4x4 &propPose,bool fp){
        using V=QVector3D;using Vertex=fps::visual::Vertex;
        const auto z=stroke(p);
        auto &mesh=skinMesh;mesh.clear();mesh.reserve(26000);
        auto unit=[](V v){return v.normalized();};
        auto mix=[](V a,V b,float t){return a+(b-a)*t;};
        auto normal=[](V a,V b){return V::crossProduct(a,b).normalized();};
        auto make=[](V pt,V n,V rgb){
            return Vertex{{pt.x()*.001f,pt.y()*.001f,pt.z()*.001f},{n.x(),n.y(),n.z()},{rgb.x(),rgb.y(),rgb.z()},{0,0},{0,.65f,3}};
        };
        const V skin(1.047f,.878f,.866f),rose(1.03f,.748f,.735f);
        struct Section{V p;float w,h;};
        // Sweep smooth elliptical skin sections over each articulated chain.
        auto loft=[&](std::initializer_list<Section> keys,V lateral,V shade,bool nail){
            const auto* k=keys.begin();int count=int(keys.size());
            int seg=fp?14:8,steps=fp?3:2;
            Vertex a[16],b[16];V lastDir;
            for(int t=0;t<=(count-1)*steps;t++){
                int i=std::min(t/steps,count-2);float u=float(t-i*steps)/steps;
                auto p0=k[i].p,p1=k[i+1].p;
                auto d0=(p1-k[std::max(0,i-1)].p)*.5f,d1=(k[std::min(count-1,i+2)].p-p0)*.5f;
                V center=p0+u*(d0+u*(3*(p1-p0)-2*d0-d1+u*(2*(p0-p1)+d0+d1)));
                V dir=unit(d0+u*(2*(3*(p1-p0)-2*d0-d1)+u*3*(2*(p0-p1)+d0+d1)));
                if(t)lateral=QQuaternion::rotationTo(lastDir,dir).rotatedVector(lateral);
                V up=normal(dir,lateral);lateral=normal(up,dir);lastDir=dir;
                float w=k[i].w+(k[i+1].w-k[i].w)*u,h=k[i].h+(k[i+1].h-k[i].h)*u;
                for(int m=0;m<seg;m++){
                    float angle=6.2831853f*m/seg,x=cosf(angle),y=sinf(angle);
                    V pt=center+lateral*(w*x)+up*(h*y);
                    V n=unit(lateral*(x*h)+up*(y*w)-dir*(h*(k[i+1].w-k[i].w)*x*x+w*(k[i+1].h-k[i].h)*y*y)/std::max(.1f,(p1-p0).length()));
                    float blush=nail?.19f+.52f*float(t)/(steps*(count-1)):.04f;
                    V color=mix(shade,rose,blush);
                    if(nail&&i>=count-4&&y>.77f&&t<(count-1)*steps-1)color=mix(color,V(1.1f,.87f,.88f),.85f);
                    b[m]=make(pt,n,color);
                }
                for(int m=0;t&&m<seg;m++){
                    int l=(m+1)%seg;mesh.insert(mesh.end(),{a[m],a[l],b[m],b[m],a[l],b[l]});
                }
                std::copy(b,b+seg,a);
            }
        };
        const auto propPoint=[&](float x,float y,float zz){return propPose.map(V(x,y,zz)*.001f)*1000;};
        const V O=propPoint(0,z.bottle?72:0,0);
        const V U=unit(propPose.mapVector({0,1,0})),R=unit(propPose.mapVector({1,0,0})),T=unit(propPose.mapVector({0,0,1}));
        const float scale=propPose.mapVector({1,0,0}).length();
        for(int side=0;side<2;side++){
            int i=17+3*side;
            V W=bones[i].map(j[i])*1000,E=bones[i-1].map(j[i-1])*1000;
            V fore=unit(W-E);
            float open=side?1-z.join:easeThrow((z.open-.26f)/.74f);
            // Support hand only, after contact breaks and before forward acceleration.
            const float reach=side?easeThrow((z.pull-.28f)/.55f)*(1-easeThrow((z.torso-.07f)/.65f))*open:0.f;
            float mirror=side?-1:1;
            V F=side?unit(V(.46,.48,-.87)):z.low?unit(V(-.38,.38,-1)):unit(V(-.32-.3*z.follow,.82-.43*z.follow,-.86));
            V A=side?unit(V(.72,-.62,.23)):z.low?unit(V(.85,.48,-.27)):unit(V(-.61,.72,.34));
            V D=normal(A,F)*mirror;
            if(side)D=unit(V(-.22,.49,.88));
            else if(z.low)D=unit(V(.63,-.83,-.49));
            else D=unit(V(-.23,.57,.83));
            if(reach>0){
                F=unit(mix(F,unit(V(.69f,z.low?.46f:.56f,-.46f)),reach));
                D=unit(mix(D,unit(V(.21f,.37f,.93f)),reach));
            }
            A=normal(F,D)*(-mirror);D=normal(A,F)*(-mirror);
            V ring=propPoint(-32,z.bottle?-17:z.can||z.quick?80:57,0);
            V N=unit(R*.83f+T*.56f),B=unit(R*.56f-T*.83f);
            float radius=(z.bottle?15.f:z.can||z.quick?34.f:41.f)*scale;
            V H=side?unit(ring-W):B;
            V axis=side?unit(V(.14,.935,.27)):U;
            V back=side?unit(V(-.28,.22,.9)):N;
            V center=side?ring-H*35-axis*17+back*8:O+N*(radius+9)+B*4-U*5;
            if(side&&z.bottle)center=O-U*46-R*25+T*15;
            if(!fp&&side)center=W+H*65;
            V flat=W+F*71;
            V knuckles=mix(center,flat,open);
            V span=unit(mix(axis,A,open));
            V curve=unit(mix(back,D,open));
            V line=unit(knuckles-W);span=unit(span-line*V::dotProduct(line,span));
            auto palm=[&](float t){return mix(W,knuckles,t)+curve*(sin(t*3.14159f)*4.5f);};
            // Reconstruct a single skin over the palm and opposed thumb with surface nets (mm).
            V target=side?ring-H*4-T*7:O-R*(radius*.11f)+T*(radius+6)+U*5;
            if(side&&z.bottle)target=O-U*21+R*8-T*24;
            V Z=normal(line,span);
            auto local=[&](V p){p-=W;return V(V::dotProduct(p,span),V::dotProduct(p,line),V::dotProduct(p,Z));};
            auto global=[&](V p){return W+span*p.x()+line*p.y()+Z*p.z();};
            // The palmar normal follows the hand and mirrors across the two wrists.
            const V volar=-mirror*Z;
            V anchor=palm(.44f)+span*13;
            V held=side?ring-H*32-T*16:O+R*(radius*.91f)+T*(radius*.79f)+U*1;
            if(side&&z.bottle)held=O-U*34-R*20;
            V baseDir=unit(mix(unit(held-anchor)+span*.25f,unit(F*9+A*20-D*7),open));
            V mcp=anchor+baseDir*23;
            V aim=unit(mix(unit(target-mcp),unit(F*.65f+A*.76f-D*.31f),open));
            V pole=(side?-back:T);
            pole=mix(pole,-D,open);pole=unit(pole-aim*V::dotProduct(aim,pole));
            float bend=.09f+(1-open)*(z.bottle?.42f:.28f);
            V ip=mcp+unit(aim+pole*bend)*20;
            V end=ip+unit(aim-pole*bend*1.26f)*14;
            if(reach>0){
                // Rotate fixed-length segments, with a soft flexion at the tip.
                const V out=unit(line*.56f+span*.77f+volar*.28f);
                const V prox=unit(line*.74f+span*.63f+volar*.27f);
                const V last=unit(line*.94f+span*.22f+volar*.41f);
                V middle=unit(mix(unit(ip-mcp),prox,reach));
                V distal=unit(mix(unit(end-ip),last,reach));
                mcp=anchor+unit(mix(baseDir,out,reach))*23;
                ip=mcp+middle*20;
                end=ip+distal*14;
            }
            struct Bone{V a,d;float inv,r,dr,k;};
            Bone boneset[36];int nb=0;
            auto add=[&](V a,V b,float r,float s,float k){
                V d=local(b)-local(a);
                boneset[nb++]={local(a),d,1.f/std::max(.01f,d.lengthSquared()),r,s-r,k};
            };
            add(W-fore*74,W-fore*25,17,16,0);
            add(W-fore*25,W,16,16,6);
            // Continuous metacarpal arch. The thenar pad sits on its volar face.
            add(W,knuckles,14-reach,10-2*reach,7);
            add(palm(.20f)+span*8+volar*6,palm(.49f)+span*12+volar*8,7,9,6);
            add(anchor+volar*3,mcp,9.2f,8.6f,6);
            if(reach>.001f){
                V web=palm(.6f)+span*18+volar*3;
                add(web,mix(web,mcp,reach*.68f),6*reach,5*reach,5*reach);
            }
            add(mcp,ip,9.4f-reach,7.8f-.8f*reach,3);
            add(ip,end,7.8f-.8f*reach,6.6f-.85f*reach,2);
            // Support pose: continuous knuckles, individual phalanges and nail beds.
            const bool articulated=reach>.001f && open>.9999f;
            V tips[4],pips[4],nails[4];
            if(articulated){
                const float lengths[]={68,75,69,54},widths[]={7.1f,7.4f,6.95f,6.f};
                const float fan[]={.145f,.012f,-.099f,-.29f};
                const float bendAtPip[]={.32f,.39f,.52f,.62f};
                const float stagger[]={2,0,3,10};
                for(int d=0;d<4;d++){
                    float row=23.3f-15.2f*d, r=widths[d], l=lengths[d];
                    V root=flat+A*row-F*stagger[d]+D*(d==1?1.f:-1.f);
                    V a=unit(F+A*fan[d]-D*(.02f+.04f*d));
                    V b=unit(a-D*bendAtPip[d]);
                    V c=unit(b-D*(.15f+.05f*d)-A*fan[d]*.30f);
                    auto jointAt=[&](float t){
                        V origin=flat+A*row-F*(d==3?8:d==0?2:0);
                        V previous=origin+unit(F+A*((1.34f-d)*.124f))*l*t-D*(t*t*(8+d*4.2f));
                        V shape=root+l*(a*std::min(t,.46f)+b*std::clamp(t-.46f,0.f,.30f)+c*std::max(0.f,t-.76f));
                        return mix(previous,shape,reach);
                    };
                    V k=jointAt(0),p1=jointAt(.46f),p2=jointAt(.76f),p3=jointAt(1);
                    add(palm(.65f)+span*row*.68f,k,8.8f,r+.35f,6);
                    add(k,jointAt(.32f),r+.25f,r*.88f,3);
                    add(jointAt(.32f),p1,r*.88f,r*.96f,1.2f);
                    add(p1,p2,r*.91f,r*.77f,1.4f);
                    add(p2,p3,r*.80f,r*.65f,1.2f);
                    tips[d]=p3;pips[d]=p1;nails[d]=unit(p3-p2);
                }
            }
            float step=fp?(articulated?2.05f:2.65f):4.2f;
            V lo(-36,-12,-24),hi(36,(knuckles-W).length()+15,24);
            for(int i=0;i<nb;i++)for(V q:{boneset[i].a,boneset[i].a+boneset[i].d})
                for(int k=0;k<3;k++){float r=std::max(boneset[i].r,boneset[i].r+boneset[i].dr)+6;
                    lo[k]=std::min(lo[k],q[k]-r);hi[k]=std::max(hi[k],q[k]+r);}
            int nx=ceilf((hi.x()-lo.x())/step)+1,ny=ceilf((hi.y()-lo.y())/step)+1,nz=ceilf((hi.z()-lo.z())/step)+1;
            int stride[]={1,nx,nx*ny},size=nx*ny*nz;
            static thread_local std::vector<float> field;
            static thread_local std::vector<Vertex> nodes;
            field.assign(size,30.f);nodes.resize(size);
            for(int i=0;i<nb;i++){
                auto &b=boneset[i];V c=(b.a-lo)/step;
                int start[3],stop[3];float pad=((i==2?24.f:0.f)+b.r+std::max(0.f,b.dr)+10)/step;
                for(int k=0;k<3;k++){float l=c[k]+b.d[k]/step;start[k]=std::max(0,int(std::min(c[k],l)-pad));stop[k]=std::min(k==0?nx:k==1?ny:nz,int(std::max(c[k],l)+pad)+1);}
                for(int z0=start[2];z0<stop[2];z0++)for(int y=start[1];y<stop[1];y++)for(int x=start[0];x<stop[0];x++){
                    V v=lo+V(x,y,z0)*step-b.a;
                    float t=std::clamp(V::dotProduct(v,b.d)*b.inv,0.f,1.f);
                    V residual=v-b.d*t;
                    if(i==2){
                        const float across=6+14*t*(2-t)-reach*1.5f;
                        const float lateral=fabsf(residual.x());
                        const float lift=4*t*(1-t)*V::dotProduct(curve,Z)*3.f;
                        const float edge=std::max(0.f,lateral-across);
                        const float rounding=std::min(lateral,across)/across;
                        // Round the distal edge toward the little finger and expose the finger bases.
                        const float distal=std::clamp((t-.62f)/.38f,0.f,1.f);
                        const float inset=distal*distal*(1.5f+3.f*rounding*rounding+(v.x()<0?2.f:0.f)*rounding);
                        residual.setY(std::max(0.f,v.y()-b.d.y()+inset)+std::min(0.f,v.y()));
                        residual.setX(edge);
                        residual.setZ(residual.z()-lift+mirror*1.8f*rounding*rounding);
                    }
                    float d=residual.length()-b.r-t*b.dr;
                    float &f=field[x+nx*(y+ny*z0)];
                    float h=std::max(0.f,b.k-fabsf(f-d));
                    f=std::min(f,d)-h*h/(4*b.k+.001f);
                }
            }
            for(int a=0;a<nz-1;a++)for(int y=0;y<ny-1;y++)for(int x=0;x<nx-1;x++){
                int idx=x+nx*(y+ny*a);
                auto v=field.data()+idx;
                if(fabsf(*v)>step*2)continue;
                float d[8];int mask=0;
                for(int k=0;k<8;k++){d[k]=v[(k&1)+((k>>1)&1)*nx+(k>>2)*nx*ny];if(d[k]<0)mask|=1<<k;}
                if(mask==0||mask==255)continue;
                V pt,n;int hits=0;
                for(int j=0;j<3;j++)for(int k=0;k<8;k++)if(!(k&(1<<j))){
                    float f=d[k],g=d[k|(1<<j)];n[j]+=g-f;
                    if((f<0)==(g<0))continue;
                    V q(k&1,(k>>1)&1,k>>2);q[j]=f/(f-g);pt+=q;hits++;
                }
                V p0=global(lo+(V(x,y,a)+pt/float(hits))*step);
                V norm=unit(span*n.x()+line*n.y()+Z*n.z());
                V tone=mix(skin,rose,.04f+.52f*std::clamp(1.f-(end-p0).length()/32,0.f,1.f));
                if(articulated){
                    float blush=0,polish=0;
                    for(int d=0;d<4;d++){
                        V delta=p0-tips[d];float h=V::dotProduct(delta,nails[d]);
                        blush=std::max(blush,std::max(1-delta.lengthSquared()/420.f,.62f-(p0-pips[d]).lengthSquared()/260.f));
                        float across=V::dotProduct(delta,normal(nails[d],D));
                        float rim=1-(h+3)*(h+3)/35-across*across/(d==3?8:12);
                        if(V::dotProduct(norm,D)>.48f)polish=std::max(polish,std::clamp(2.5f*rim,0.f,1.f));
                    }
                    tone=mix(tone,V(1.05f,.64f,.62f),blush*.54f*reach);
                    tone=mix(tone,V(1.07f,.86f,.85f),polish*reach);
                    tone*=1-reach*(.035f+.07f*(1-std::max(0.f,V::dotProduct(norm,D))));
                }
                nodes[idx]=make(p0,norm,tone);
                for(int j=0;j<3;j++)if((d[0]<0)!=(d[1<<j]<0)){
                    int u=stride[(j+1)%3],w=stride[(j+2)%3];
                    if(d[0]>0)std::swap(u,w);
                    auto b=nodes.data()+idx;
                    mesh.insert(mesh.end(),{b[0],b[-u],b[-u-w],b[0],b[-u-w],b[-w]});
                }
            }
            if(articulated)continue;
            for(int digit=0;digit<4;digit++){
                const float L[]={65,72,67,52},width[]={7.6,7.9,7.45,6.25};
                float len=L[digit],w=width[digit],row=23.3f-digit*15.2f;
                V root=center+axis*row-back*(digit==3?4.f:0.f);
                V extend=flat+A*row-F*(digit==3?8:digit==0?2:0);
                float splay=(1.34f-digit)*(side?.124f:.099f);
                auto rest=[&](float t){
                    if(reach>0){
                        const float curl[]={.18f,.27f,.33f,.39f};
                        V a=unit(F+A*(splay*.94f)-D*(.02f+digit*.021f));
                        V b=unit(a-D*curl[digit]);
                        V c=unit(b-D*(curl[digit]*.60f));
                        V relaxed=extend+len*(a*std::min(t,.43f)+b*std::clamp(t-.43f,0.f,.32f)+c*std::max(0.f,t-.75f));
                        return mix(extend+unit(F+A*splay)*len*t-D*(t*t*(8.f+digit*4.2f)),relaxed,reach);
                    }
                    return extend+unit(F+A*splay)*len*t-D*(t*t*(side?8.f+digit*4.2f:6.f+digit*7.5f));};
                float k=side?open:easeThrow((open-.067f*digit)/.8f);
                auto pad=[&](float t){
                    V grip;
                    if(!side){
                        float r=radius+w*.85f;
                        if(!z.bottle&&!z.can&&!z.quick)r-=fabsf(row-5)*.19f;
                        float theta=std::min(3.44f,len/r)*t+(z.quick?.125f:z.can?.04f:0.f);
                        grip=O+U*(row-5+4*t)+N*(r*cosf(theta))+B*(4+r*sinf(theta));
                        if(z.bottle)grip+=U*(-3*t);
                    }else if(!digit){
                        V tip=z.bottle?O-U*22-R*19+T*19:ring+T*2;
                        grip=mix(root,tip,t)+back*(sinf(3.14159f*t)*13);
                    }else if(z.bottle){
                        float ang=t*len/34;
                        grip=O+U*(row-46)+R*(-30*cosf(ang))+T*(16+19*sinf(ang));
                    }else{
                        grip=root+H*(len*.55f*sinf(t*2.42f))-back*(25*(1-cosf(t*2.45f)))+axis*(3*t);
                    }
                    auto joint=mix(grip,rest(t),k);
                    return joint+unit(mix(H,F,.5f))*((side?5:16)*t*4*k*(1-k));
                };
                // Carry the knuckle web to the grip instead of leaving the root ring exposed.
                auto base=palm(.75f)+span*(row*.85f);
                V end=pad(1),dist=unit(end-pad(.86));
                V fingerAxis=normal(curve,pad(.27)-pad(0));
                loft({{base,6.8f,6.4f},{mix(base,pad(0),.56f),w*1.13f,w*1.11f},{pad(0),w*1.04f,w*1.04f},{pad(.2),w*.94f,w*.93f},{pad(.43),w*.96f,w*.92f},{pad(.59),w*.87f,w*.85f},{pad(.74),w*.84f,w*.81f},{pad(.9),w*.76f,w*.74f},{end,w*.56f,w*.52f},{end+dist*2.9f,.22f,.22f}},fingerAxis,skin,true);
            }
        }
        if(!gripVao.isCreated()){gripVao.create();gripBuffer.create();}
        gripVao.bind();gripBuffer.bind();gripBuffer.setUsagePattern(QOpenGLBuffer::StreamDraw);
        gripBuffer.allocate(mesh.data(),int(mesh.size()*sizeof(Vertex)));
        int offset=0;
        for(int n=0;n<5;n++){
            int count=n==3?2:3;
            glEnableVertexAttribArray(n);glVertexAttribPointer(n,count,GL_FLOAT,GL_FALSE,sizeof(Vertex),reinterpret_cast<void*>(size_t(offset)*4));offset+=count;
        }
        m_program.setUniformValue("model",model);m_program.setUniformValue("normalMatrix",model.normalMatrix());
        m_program.setUniformValue("tint",V(1,1,1));m_program.setUniformValue("glow",0.f);
        m_program.setUniformValue("contactShadow",0.f);m_program.setUniformValue("scenery",0.f);
        bool cull=glIsEnabled(GL_CULL_FACE);glDisable(GL_CULL_FACE);glDrawArrays(GL_TRIANGLES,0,int(mesh.size()));
        if(cull)glEnable(GL_CULL_FACE);gripBuffer.release();gripVao.release();m_vao.bind();
    }

    void drawKnife(const fps::Player &p,const QMatrix4x4 &projection){
        using namespace fps::visual;
        auto motion=foreground::action(p.meleeStage,p.meleeTime,p.melee &&
            (p.meleeAttacking || (p.meleeStage==1 && p.meleeSerial && p.meleeTime>=fps::meleeDuration(1))),
            float(p.meleeEntryLift));
        // Move only the forearm pole, leaving the held object and wrist
        // exactly on the authored stop while fabric settles.
        if(p.melee && p.meleeAttacking && p.meleeStage==2)
            motion.sleeve+=foreground::sleeveAccent(p.meleeTime);
        bool toss=!p.heldSkill.empty()||p.cast>0;
        auto z=stroke(p);
        QVector3D support,gripOffset;
        QQuaternion supportRot;
        float bottleRoll=0,bank=0,gearScale=z.bottle?.78f:z.can?.79f:z.quick?.72f:.78f;
        if(toss){
            using V=QVector3D;
            float l=z.pull,t=z.torso,f=z.flick,e=z.elbow,h=z.follow,r=z.down;
            float swing=z.bottle?1.13f:z.quick?.8f:z.can?.93f:1.f;
            V home(z.bottle?.164f:.143f,z.bottle?-.092f:-.105f,-.348f);
            auto start=betweenPose({.31f,-.47f,-.24f},home,z.draw);
            start+=V(-.062f,.014f,-.014f)*z.join;
            V wind=z.low?V(.28f*swing,-.27f,-.27f):V(.49f*swing,z.quick?.034f:.108f,-.244f);
            auto hand=betweenPose(start,wind,l);
            auto release=z.low?V(.112f,-.135f,-.48f):V(.075f,.019f,-.55f);
            hand=betweenPose(hand,release,f);
            hand+=V(-.054f*(e-f),(z.low?-.078f:.128f)*4*f*(1-f),-.12f*(e-f));
            hand+=z.low?V(-.148f*swing,.185f*swing,-.07f)*h:V(-.334f*swing,-.211f,-.052f)*h;
            hand+=V(-.085f,-.36f,.25f)*r;
            motion.origin=hand;
            bottleRoll=(z.low?-23.f:29.f)*l-(z.low?-52.f:68.f)*f-21*h;
            bank=-11+13*l-18*f-38*h;
            auto turn=QQuaternion::fromEulerAngles(bottleRoll,(-13*l+9*e+30*h+33*z.open)*swing,bank+11-56*z.open);
            motion.orientation=turn*motion.orientation;
            gripOffset=motion.orientation.conjugated().rotatedVector(turn.rotatedVector(V(z.bottle?-.011f:-.013f,z.bottle?.004f:.014f,z.bottle?-.018f:-.024f)));
            motion.withdraw=.11f+.63f*z.join+.36f*t;
            motion.sleeve=V(.25f,-.56f,.145f)+V(.14f,.19f,.03f)*l*(1-e);
            support=betweenPose({-.24f,-.32f,-.22f},{-.16f,-.138f,-.249f},z.draw);
            support=betweenPose(support,V(z.bottle?.061f:.009f,z.bottle?-.126f:-.068f,-.311f),z.join);
            support=betweenPose(support,z.low?V(-.153f,-.082f,-.33f):V(-.119f,-.045f,-.414f),l);
            support+=V(-.13f,-.238f,.147f)*t+V(-.11f,-.14f,.05f)*h;
            supportRot=QQuaternion::fromEulerAngles(14*l-18*t,12*z.join-7*l,23*z.join-19*l);
        }

        const auto frame=viewmodelLocomotion(m_worldLocomotion[p.id].state());
        if(!activeModel().ready() || !activeModel().asset().poses.count("fp_creed")){
            auto pose=frame;
            pose.translate(motion.origin);
            pose.rotate(motion.orientation);
            pose.scale(.6f*.63f);
            draw("equipped",pose,{1,1,1});
            draw("fallback_glove",pose,{1,1,1});
            return;
        }
        const auto &b=activeModel().pose("fp_creed");
        // The dragon pack has a long drape on its upper arm. Allow room
        // for it beyond the right edge; the whole arm retains its bind lengths.
        if(!toss&&activeModel().asset().name.startsWith(QStringLiteral("紫发龙翼"))){
            const float out=meleeEase((motion.origin.x()-.279f)/.18f);
            motion.origin.setX(motion.origin.x()+.52f*out);
        }
        // Reference pose in camera space, fitted to the supplied 16:9 frame.
        // The same solved hand palette drives the sleeve, hand and prop.
        const auto &rig=b.rig;
        const auto &j=rig.bind;
        const auto grip=motion.orientation;
        const float fit=.63f;
        const QVector3D socket(-.006f,.015f,-.012f);
        const auto leftRot=QQuaternion(.542f,.352f,.114f,-.756f).normalized();
        auto animated=locomotionPalette(rig,{},b.gunOrigin);
        for(int side=0;side<2;++side){
            const int h=15+side*3,e=h+1,w=h+2;
            const float upper=(j[e]-j[h]).length(),lower=(j[w]-j[e]).length();
            const float pull=motion.withdraw;
            auto rot=side?QQuaternion::fromEulerAngles(-11*pull,13*pull,18*pull)*leftRot:grip;
            auto wrist=side?QVector3D(-.165f,-.116f,-.225f)+
                QVector3D(-.103f,-.163f,.012f)*pull+
                QVector3D(-.025f,.019f,-.014f)*(4*pull*(1-pull)):
                motion.origin+grip.rotatedVector(j[w]-b.gunOrigin-socket);
            if(toss&&side){wrist=support;rot=supportRot*leftRot;}
            const float sign=side?-1.f:1.f;
            auto shoulder=wrist+QVector3D(.41f*sign,-.46f,.82f).normalized()*(upper+lower)*.82f;
            auto arm=solveLeg(shoulder,wrist,upper,lower,{sign*.5f,-.9f,.28f});
            if(side || !motion.sleeve.isNull()){
                // Stage the cropped arm from the wrist. Translate its shoulder
                // along with the elbow so both bind lengths remain unchanged.
                const auto offset=arm.knee-wrist;
                const auto direction=side?QVector3D(-.62f,-.66f,.43f).normalized():
                    (offset.normalized()*(1-std::min(1.f,motion.sleeve.length()))+
                                      motion.sleeve).normalized();
                const auto delta=direction*lower-offset;
                arm.knee+=delta;
                shoulder+=delta;
            }
            animated[h]=arm_detail::skin(j[h],shoulder,arm_detail::between(j[e]-j[h],arm.knee-shoulder,{0,1,0}));
            const auto align=arm_detail::between(j[w]-j[e],arm.ankle-arm.knee,{0,1,0});
            const auto axis=(arm.ankle-arm.knee).normalized();
            const auto twist=rot*align.conjugated();
            const auto q=QQuaternion(twist.scalar(),axis*QVector3D::dotProduct(twist.vector(),axis)).normalized();
            animated[e]=arm_detail::skin(j[e],arm.knee,q*align);
            animated[w]=arm_detail::skin(j[w],arm.ankle,rot);
        }
        const auto arms=frame;
        m_vao.release();m_program.release();
        activeModel().draw("fp_creed",arms,projection,{},0,true,nullptr,nullptr,0,nullptr,&animated,motion.withdraw,false,toss?-1:0);
        m_program.bind();m_vao.bind();
        m_program.setUniformValue("vp",projection);m_program.setUniformValue("eye",QVector3D{});
        const auto wrist=animated[17];
        if(toss){
            {
                auto m=arms;m.translate(motion.origin+motion.orientation.rotatedVector(gripOffset));
                m.rotate(bottleRoll,1,0,0);m.rotate(bank,0,0,1);m.scale(gearScale);
                if(p.variant==2)m.translate(0,-.072,0);
                if(!p.heldSkill.empty())prop(p.heldSkill,m);
                fingers(p,arms,animated,j,arms.inverted()*m,true);
            }
            return;
        }
        draw("equipped",arms*wrist*transform(b.gunOrigin+socket,QVector3D(1,1,1)*b.gunScale*fit),{1,1,1});
    }
    void drawTables(const fps::Map &map){
        if(!map.supply)return;
        for(size_t i=map.walls.size()-map.spawns.size();i<map.walls.size();++i){
            const auto &box=map.walls[i];
            if((box.center-m_eye).length()>80)continue;
            auto model=fps::visual::transform(qv(box.center));
            draw("supply_table",model,{1,1,1});
            for(int j=0;j<3;++j)
                draw(bareWeaponMeshName(fps::TableOrder[j]),model*m_display[j],{1,1,1});
        }
    }
    QMatrix4x4 m_display[3];
    void fitDisplay(fps::WeaponKind k,const fps::visual::Mesh &mesh){
        auto it=std::find(fps::TableOrder.begin(),fps::TableOrder.end(),k);
        if(it==fps::TableOrder.end() || mesh.empty())return;
        int slot=int(it-fps::TableOrder.begin());
        QVector3D lo(1e4,1e4,1e4),hi=-lo;
        for(auto &v:mesh)for(int i=0;i<3;++i){
            lo[i]=std::min(lo[i],v.position[i]);hi[i]=std::max(hi[i],v.position[i]);
        }
        float scale=std::min({1.f,.93f/(hi.z()-lo.z()),.62f/(hi.y()-lo.y())});
        auto &m=m_display[slot];m.setToIdentity();
        m.translate((slot-1)*.79f,.467f-lo.x()*scale,0);
        m.rotate(90,0,0,1);m.scale(scale);
        m.translate(0,-.5f*(lo.y()+hi.y()),-.5f*(lo.z()+hi.z()));
    }
    fps::visual::Mesh supplyTable(){
        using namespace fps::visual;
        Mesh parts;const auto unit=cube();
        const QVector3D steel(.15,.22,.26),slate(.23,.31,.34),yellow(.91,.62,.16);
        auto box=[&](QVector3D p,QVector3D s,QVector3D color){append(parts,unit,transform(p,s),color);};
        box({0,.4,0},{2.42,.10,1.04},slate);
        box({0,.31,0},{2.36,.09,1.0},steel);
        for(float side:{-1.f,1.f}){
            for(float end:{-1.f,1.f})box({side*1.12f,-.085f,end*.43f},{.10f,.73f,.10f},steel);
            box({side*1.12f,-.30f,0},{.09f,.08f,.89f},slate);
            box({0,.4f,side*.521f},{2.4f,.026f,.005f},yellow);
            box({0,-.225f,side*.43f},{2.25f,.08f,.09f},steel);
        }
        for(int j=-1;j<=1;++j){
            box({.79f*j,.456f,0},{.74f,.012f,.96f},{.095,.14,.165});
            box({.79f*j-.34f,.463f,0},{.015f,.005f,.9f},yellow);
        }
        return parts;
    }


    void drawWorldCharacter(QVector3D position,float yaw,fps::WeaponKind kind,
                            const fps::visual::GaitState *gait,bool grounded,const fps::Player *actor=nullptr,fps::Id dummy=0){
        const float distance=(position-qv(m_eye)).length();
        if(distance>4){
            const QVector3D center=position+QVector3D(0,.9f,0),extent(.9f,1.1f,1.1f);
            for(int axis=0;axis<3;++axis)for(int sign:{-1,1}){
                const QVector4D p=m_worldVp.row(3)+float(sign)*m_worldVp.row(axis);
                if(QVector3D::dotProduct(p.toVector3D(),center)+p.w()+
                    std::abs(p.x())*extent.x()+std::abs(p.y())*extent.y()+std::abs(p.z())*extent.z()<0)return;
            }
        }
        const Pulse *hit=(dummy||actor)&&!maskPass&&!entering()?lastPulse(dummy?dummy:actor->id,dummy!=0):nullptr;
        const float age=hit?float(fxTime-hit->at):2.f;
        if(grounded&&distance<45){
            glEnable(GL_BLEND);glBlendFunc(GL_SRC_ALPHA,GL_ONE_MINUS_SRC_ALPHA);glDepthMask(GL_FALSE);
            draw("contact_shadow",fps::visual::transform(position,{.43f,1,.30f}),{1,1,1});
            glDepthMask(GL_TRUE);glDisable(GL_BLEND);
        }
        QMatrix4x4 model;model.translate(position);model.rotate(-yaw,0,1,0);
        const bool toss=actor&&(!actor->heldSkill.empty()||actor->cast>0);
        const bool blade=toss||(actor && actor->melee);
        const QString pose=blade?QStringLiteral("world_creed"):"world_"+fps::visual::characterPose(kind);
        const bool remote=actor&&actor->id!=m_session.playerId();
        const auto id=remote?QString::fromStdString(actor->appearance):QString();
        auto *modelSet=remote?appearance(id):&currentEntry();
        if(!modelSet)return;
        auto &lod=modelSet->lod;
        auto &character=distance>18&&lod.ready()&&!(remote&&kind==fps::WeaponKind::Pistol)?lod:modelSet->full;
        if(character.ready()&&(remote||maskPass||distance<45||lod.ready()||character.asset().name.startsWith("橙发菊花女仆")||character.asset().name.startsWith("鲸尾女仆可爱版"))&&character.asset().poses.count(pose)){
            m_vao.release();m_program.release();
            const fps::visual::GaitState state=gait?*gait:fps::visual::GaitState{};
            const auto &b=character.pose(pose);
            const auto gesture=blade?gestureFor(*actor):fps::visual::MeleeGesture{};
            fps::visual::JointPalette previewBones{};
            const bool knifeRig=blade&&b.rig.enabled&&b.rig.coordinated;
            QMatrix4x4 knifeSocket;
            if(knifeRig&&!toss){
                using namespace fps::visual;
                const auto &j=b.rig.bind;
                auto base=meleeWorldGuardBase(b.rig,locomotionPalette(b.rig,state,b.gunOrigin));
                auto strike=meleeHandMotion(gesture,base[17].map(j[17]),false);
                auto &bones=previewBones;
                bones=meleeUpperPalette(b.rig,base,strike,gesture);
                // Compose gaze after the authored attack so it cannot cancel the camera pitch.
                const float pitch=peerAim[actor->id].pitch;
                auto turn=[&](int joint,float degrees){
                    auto c=bones[joint].map(j[joint]);
                    QMatrix4x4 m;m.translate(c);m.rotate(degrees,1,0,0);m.translate(-c);return m;
                };
                auto lumbar=turn(12,pitch*.14f);
                auto chest=lumbar*turn(13,pitch*.24f);
                bones[12]=lumbar*bones[12];bones[13]=chest*bones[13];
                bones[14]=chest*turn(14,pitch*.62f)*bones[14];
                auto right=chest*turn(15,pitch*.62f);
                for(int i=15;i<=17;++i)bones[i]=right*bones[i];
                knifeSocket=bones[17];

                // Match the foreground withdrawal curve, with a real shoulder and fixed bone lengths.
                auto motion=foreground::action(actor->meleeStage,actor->meleeTime,
                    actor->meleeAttacking||(actor->meleeStage==1&&actor->meleeSerial&&actor->meleeTime>=fps::meleeDuration(1)),
                    float(actor->meleeEntryLift));
                float pull=std::clamp(motion.withdraw,0.f,1.f);
                auto support=chest*turn(18,pitch*.4f);
                auto shoulder=bones[18].map(j[18]);
                float upper=(j[19]-j[18]).length(),lower=(j[20]-j[19]).length();
                auto local=bones[13];
                auto target=shoulder+local.mapVector(QVector3D(-.012f-.09f*pull,-.052f-.145f*pull,
                    -(upper+lower)*(.676f-.13f*pull)));
                auto arm=solveLeg(shoulder,target,upper,lower,local.mapVector({-.58f,-1,.18f}));
                auto orient=[&](int k,QVector3D start,QVector3D end){
                    return arm_detail::skin(j[k],start,arm_detail::between(j[k+1]-j[k],end-start,{0,1,0}));
                };
                bones[18]=support*orient(18,shoulder,arm.knee);
                bones[19]=support*orient(19,arm.knee,arm.ankle);
                auto wrist=arm_detail::rotation(local)*QQuaternion::fromEulerAngles(-11*pull,13*pull,18*pull)
                    *QQuaternion(.542f,.352f,.114f,-.756f).normalized();
                if(character.asset().poses.count("fp_creed")){
                    const auto &fp=character.pose("fp_creed");
                    for(size_t k=0;k<b.sourceDrivers.size()&&k<fp.sourcePalette.size();++k)
                        if(b.sourceDrivers[k]==20){
                            wrist=wrist*arm_detail::rotation(fp.sourcePalette[k]*b.sourcePalette[k].inverted());break;
                        }
                }
                bones[20]=support*arm_detail::skin(j[20],arm.ankle,wrist);
            }
            QMatrix4x4 entryGun;
            const bool readyGrip=entering()&&!lobby&&actor&&!gait&&pose=="world_pistol" &&
                character.asset().poses.count("fp_pistol");
            const bool aimingActor=remote&&!blade;
            const bool pistolGrip=aimingActor&&pose=="world_pistol"&&character.asset().poses.count("fp_pistol");
            if(readyGrip||aimingActor){
                const auto &fp=character.pose(readyGrip||pistolGrip?"fp_pistol":pose);
                const auto &j=b.rig.bind;
                previewBones=fps::visual::locomotionPalette(b.rig,state,b.gunOrigin);
                // These two rigs have a more tucked world_pistol bind pose.
                const auto &name=character.asset().name;
                const float extension=name.startsWith(QStringLiteral("鲸尾"))?.128f:
                                      name.startsWith(QStringLiteral("橙发"))?.115f:0.f;
                if(readyGrip)entryGun.translate(-.092f,.14f,.002f-extension);
                else {
                    auto aim=peerAim[actor->id];
                    float t=aim.rise;
                    QVector3D pivot(0,1.43f,0);
                    entryGun.translate(pivot);
                    entryGun.rotate(aim.pitch,1,0,0);
                    entryGun.translate(-pivot);
                    // The two longer rigs need more forward travel to retain a slight elbow bend.
                    const float reachOffset=pistolGrip?extension*.77f:(!b.dualWield?extension*.23f:0.f);
                    entryGun.translate(-.085f*t,(pistolGrip?.216f:.193f)*t,
                                       (pistolGrip?-.052f:.014f)*t-reachOffset*(.65f+.35f*t));
                    auto head=previewBones[14].map(j[14]);
                    QMatrix4x4 lean;lean.translate(head+QVector3D(.022f,-.016f,-.032f)*t);
                    lean.rotate(aim.pitch*.68f,1,0,0);lean.rotate(-7*t,0,0,1);lean.translate(-head);
                    previewBones[14]=lean*previewBones[14];

                }
                auto grip=readyGrip?entryGun:entryGun*character.weaponPose(pose,state);
                const QVector3D right=grip.map(j[17]);
                const QVector3D left=readyGrip||pistolGrip?right+grip.mapVector(fp.leftWrist-fp.rightWrist):grip.map(j[20]);
                for(int i:{15,18}){
                    const auto shoulder=readyGrip?j[i]:previewBones[i].map(j[i]);
                    const QVector3D wrist=i==15?right:left, delta=wrist-shoulder,axis=delta.normalized();
                    const float a=(j[i+1]-j[i]).length(),c=(j[i+2]-j[i+1]).length(),d=delta.length();
                    if(qEnvironmentVariableIsSet("GRIP_CHECK"))qInfo()<<"REACH"<<i<<a+c<<d<<j[i]<<wrist;
                    const float reach=std::min(d,.995f*(a+c));
                    const float along=(reach*reach+a*a-c*c)/(2*reach);
                    const QVector3D pole(i==15?.47f:-.47f,-1,0);
                    const auto bend=(pole-axis*QVector3D::dotProduct(axis,pole)).normalized();
                    auto elbow=shoulder+axis*(along*d/reach)+bend*std::sqrt(std::max(0.f,a*a-along*along));
                    auto bone=[](QVector3D p,QVector3D q,QVector3D x,QVector3D y){
                        QMatrix4x4 m;m.translate(x);m.rotate(QQuaternion::rotationTo(q-p,y-x));
                        m.scale((y-x).length()/(q-p).length());m.translate(-p);return m;
                    };
                    previewBones[i]=bone(j[i],j[i+1],shoulder,elbow);
                    previewBones[i+1]=bone(j[i+1],j[i+2],elbow,wrist);
                }
                previewBones[17]=grip;
                if(!readyGrip&&!pistolGrip)previewBones[20]=grip;
                else {
                QMatrix4x4 palm;
                for(size_t k=0;k<b.sourceDrivers.size()&&k<fp.sourcePalette.size();++k)
                    if(b.sourceDrivers[k]==20){
                        palm=fp.sourcePalette[k]*b.sourcePalette[k].inverted();break;
                    }
                if(pistolGrip)palm=grip*palm;
                QMatrix4x4 placement;placement.translate(left-palm.map(j[20]));
                previewBones[20]=placement*palm;
                if(b.sourcePalette.empty())previewBones[20]=previewBones[19];
                }
                if(remote&&qEnvironmentVariableIsSet("PEER_CHECK")){
                    int phase=peerAim[actor->id].rise>.98f?1:peerAim[actor->id].rise<.02f?0:-1;
                    static int prev=-2;
                    if(phase>=0&&phase!=prev){
                        prev=phase;qInfo()<<"PEER_DRAW"<<m_session.playerId()<<actor->id<<character.asset().name<<phase<<grip.map(b.gunOrigin);
                    }
                }
            }
            if(lobby && !actor && !grounded && character.asset().poses.count("lobby_relaxed")){
                character.draw("lobby_relaxed",model,m_worldVp,qv(m_eye),0,false);
                m_program.bind();m_vao.bind();
                m_program.setUniformValue("vp",m_worldVp);m_program.setUniformValue("eye",qv(m_eye));
                return;
            }
            const bool adjust=lobby && !actor && !gait && !grounded && pose=="world_pistol" &&
                character.asset().name.startsWith(QStringLiteral("鲸尾女仆可爱版")) &&
                !qEnvironmentVariableIsSet("OSD_PREVIEW_ORIGINAL");
            if(adjust){
                previewBones=fps::visual::locomotionPalette(b.rig,state,b.gunOrigin);
                const auto &j=b.rig.bind;
                // Local -Z points forward. Keep both segment lengths and rotate sleeve and hand with the bones.
                const auto align=[&](int i,QVector3D origin,QVector3D dir){
                    QMatrix4x4 m;m.translate(origin);
                    m.rotate(QQuaternion::rotationTo(j[i+1]-j[i],dir));m.translate(-j[i]);return m;
                };
                previewBones[18]=align(18,j[18],{-.061f,-.26f,-.036f});
                const auto elbow=previewBones[18].map(j[19]);
                previewBones[19]=align(19,elbow,{-.032f,-.174f,-.187f});
                previewBones[20]=previewBones[19];
            }
            const bool react=hit&&b.rig.enabled&&age<.34f;
            if(react){
                if(!(knifeRig||adjust||readyGrip||aimingActor))
                    previewBones=fps::visual::locomotionPalette(b.rig,state,b.gunOrigin);
                const auto &j=b.rig.bind;
                using Part=fps::HitPart;
                const auto part=hit->e.part;
                const float wave=std::sin(3.14159f*std::min(1.f,age/.34f))*std::exp(-7.f*age)*2.25f;
                QMatrix4x4 inv;inv.rotate(yaw,0,1,0);
                auto impulse=inv.mapVector(qv(hit->e.ray));
                auto rel=inv.mapVector(qv(hit->e.point)-position);
                float side=rel.x()>0?1.f:-1.f;
                auto bend=[&](int index,float x,float y,float z){
                    auto pivot=previewBones[index].map(j[index]);QMatrix4x4 a;
                    a.translate(pivot);a.rotate(x,1,0,0);a.rotate(y,0,1,0);a.rotate(z,0,0,1);a.translate(-pivot);return a;
                };
                const float tilt=part==Part::Leg?2:part==Part::Head?5:part==Part::Abdomen?-7:9;
                auto torso=bend(12,wave*tilt*impulse.z(),wave*side*(part==Part::Arm?-12:-3),-wave*impulse.x()*7);
                for(int i=12;i<=20;++i)previewBones[i]=torso*previewBones[i];
                if(part==Part::Head)previewBones[14]=bend(14,17*wave*impulse.z(),side*6*wave,-wave*impulse.x()*12)*previewBones[14];
                if(part==Part::Leg){
                    int hip=std::abs(j[2].x()-rel.x())<std::abs(j[6].x()-rel.x())?2:6;
                    float flex=wave*10;
                    auto thigh=bend(hip,-flex,0,0);
                    for(int i=hip;i<=hip+2;++i)previewBones[i]=thigh*previewBones[i];
                    auto knee=bend(hip+1,flex*2,0,0);
                    for(int i=hip+1;i<=hip+2;++i)previewBones[i]=knee*previewBones[i];
                    auto foot=bend(hip+2,-flex,0,0);
                    previewBones[hip+2]=foot*previewBones[hip+2];
                }
                entryGun=torso*entryGun;knifeSocket=torso*knifeSocket;
            }
            float clothDrag=0;QMatrix4x4 payload;
            if(toss){
                using namespace fps::visual;
                using V=QVector3D;
                auto z=stroke(*actor);
                const auto &j=b.rig.bind;auto &bones=previewBones;
                bones=locomotionPalette(b.rig,state,b.gunOrigin);
                float l=z.pull,t=z.torso,e=z.elbow,f=z.flick,h=z.follow,r=z.down;
                float power=z.low?.57f:z.quick?.74f:z.bottle?1.1f:z.can?.93f:1.f;
                clothDrag=power*(.65f*(l-t)-.89f*(t-h)+.31f*(h-r));
                float yaw=power*(-24*l+48*t+7*h)*(1-r);
                float pitch=power*(7*l-18*t-6*h)*(1-r);
                auto spin=[&](int i,float fraction){
                    auto center=bones[i].map(j[i]);QMatrix4x4 m;m.translate(center);
                    m.rotate(pitch*fraction,1,0,0);m.rotate(yaw*fraction,0,1,0);
                    m.rotate((l-2*t)*fraction*4*(1-r),0,0,1);m.translate(-center);return m;
                };
                auto hip=spin(12,.44f),chest=hip*spin(13,.56f);
                bones[12]=hip*bones[12];bones[13]=chest*bones[13];
                auto head=chest.map(bones[14].map(j[14]));
                QMatrix4x4 gaze;gaze.translate(head);gaze.rotate(-yaw*.85f,0,1,0);
                gaze.rotate(-pitch*.77f+actor->pitch*.56f,1,0,0);gaze.translate(-head);
                bones[14]=gaze*chest*bones[14];
                auto tilt=QQuaternion::fromEulerAngles(actor->pitch*.69f,0,0);
                for(int i:{15,18}){
                    bool right=i==15;
                    auto a=chest.map(bones[i].map(j[i]));
                    float upper=(j[i+1]-j[i]).length(),lower=(j[i+2]-j[i+1]).length();
                    V start=right?V(.065f,-.41f,-.15f):V(-.06f,-.29f,-.26f);
                    V meet=right?V(-.112f,-.124f,-.28f):V(.192f,z.bottle?-.136f:-.085f,-.285f);
                    V delta=betweenPose(start,meet,z.draw);
                    if(right){
                        V back=z.low?V(.14f,-.44f,.39f*power):V(.171f,.28f,.225f*power);
                        delta=betweenPose(delta,back,l);
                        V front=z.low?V(.02f,-.25f,-.46f):V(-.031f,.146f,-.52f);
                        delta=betweenPose(delta,front,f);
                        delta+=V(-.19f*(e-f),(z.low?-.107f:.257f)*4*f*(1-f),-.37f*(e-f));
                        delta+=z.low?V(-.125f,.47f*power,-.04f)*h:V(-.366f,-.32f,.27f)*h;
                        delta=betweenPose(delta,V(-.04f,-.43f,-.145f),r);
                    }else{
                        delta=betweenPose(delta,z.low?V(-.118f,.02f,-.39f):V(-.06f,.036f,-.509f),l);
                        delta+=V(-.148f,-.294f,.52f)*t;
                        delta=betweenPose(delta,V(.11f,-.21f,-.31f),r);
                    }
                    delta=tilt.rotatedVector(delta);
                    float lift=right&&!z.low?l*(1-e):0;
                    auto arm=solveLeg(a,a+delta,upper,lower,{right?.92f:-.86f,-.95f+.88f*lift,.59f});
                    auto skin=[&](int k,V x,V y){
                        return arm_detail::skin(j[k],x,arm_detail::between(j[k+1]-j[k],y-x,{0,1,0}));
                    };
                    bones[i]=skin(i,a,arm.knee);bones[i+1]=skin(i+1,arm.knee,arm.ankle);
                    auto v=(arm.ankle-arm.knee).normalized();
                    auto axis=(right?b.gunOrigin-j[17]:j[20]-j[19]).normalized();
                    auto wrist=QQuaternion::fromEulerAngles(right?(14*l-33*f-17*h):0,0,0);
                    bones[i+2]=arm_detail::skin(j[i+2],arm.ankle,wrist*QQuaternion::rotationTo(axis,v));
                    if(right){
                        payload.translate(arm.ankle+wrist.rotatedVector(v)*.077f);
                        payload.rotate((z.low?-22:37)*l-67*f,1,0,0);
                        if(z.bottle)payload.translate(0,-.076,0);
                    }
                }
            }

            character.draw((readyGrip||pistolGrip)&&character.asset().poses.count("entry_pistol")?QStringLiteral("entry_pistol"):pose,model,m_worldVp,qv(m_eye),0,false,gait,nullptr,
                           0,nullptr,(toss||react||knifeRig||adjust||readyGrip||aimingActor)?&previewBones:nullptr,0,distance>18&&!readyGrip,toss?-1:0,toss?clothDrag:0);
            m_program.bind();m_vao.bind();
            m_program.setUniformValue("vp",m_worldVp);m_program.setUniformValue("eye",qv(m_eye));
            if(toss){
                if(!actor->heldSkill.empty())prop(actor->heldSkill,model*payload);
                fingers(*actor,model,previewBones,b.rig.bind,payload,false);return;
            }
            if(blade){
                draw("equipped",model*knifeSocket*
                     fps::visual::transform(b.gunOrigin+QVector3D(-.006f,.015f,-.012f)*(b.gunScale/.6f),
                                             QVector3D(1,1,1)*(b.gunScale*.63f)),{1,1,1});
                return;
            }
            const auto &binding=character.pose(pose);
            const auto gun=model*entryGun*character.weaponPose(pose,gait?*gait:fps::visual::GaitState{})*
                fps::visual::transform(binding.gunOrigin,{binding.gunScale,binding.gunScale,binding.gunScale});
            drawViewWeapon(kind,gun,false,0,0);
            if(binding.dualWield){
                const auto leftGun=model*entryGun*character.weaponPose(pose,gait?*gait:fps::visual::GaitState{})*
                    fps::visual::transform(binding.leftGunOrigin,{binding.gunScale,binding.gunScale,binding.gunScale});
                drawViewWeapon(kind,leftGun,false,0,0);
            }
        }else draw("soldier_lod",model,{1.18f,.78f,.68f});
    }

    bool overviewWithoutVehicles() const {
        return entering() && !lobby && shot<carStart;
    }
    void drawFieldStations(bool shadow,bool glass){
        if(overviewWithoutVehicles() || !m_ranges.count("field_near"))return;
        if(glass){glEnable(GL_BLEND);glBlendFunc(GL_SRC_ALPHA,GL_ONE_MINUS_SRC_ALPHA);glDepthMask(GL_FALSE);}
        for(const auto &station:fps::FieldStations){
            const float distance=(qv(m_eye)-qv(station.center)-QVector3D(0,1,0)).length();
            if(!shadow&&distance>190)continue;
            const bool near=shadow||distance<38;
            if(glass&&(!near||!m_ranges.count("field_glass")))continue;
            QMatrix4x4 model;model.translate(qv(station.center));
            const float sign=station.center.z>0?-1.f:1.f;
            const auto car=entering()&&!lobby&&station.center.z*m_eye.z>0 ? arrival():ArrivalPose{0,0,-180,0,0};
            model.translate(sign*car.x,0,sign*car.z);
            model.rotate(float(station.yaw)+car.yaw,0,1,0);
            QMatrix4x4 chassis=model;
            chassis.translate(0,.48f,0);
            chassis.rotate(car.roll,0,0,1);chassis.rotate(car.pitch,1,0,0);
            chassis.translate(-32.5f,-.48f,72);
            draw(glass?"field_glass":near?"field_near":"field_far",chassis,{1,1,1});
            if(!glass && m_ranges.count("field_wheel0")){
                const double phase=shot-2.65;
                const bool rolling=entering()&&!lobby&&phase>=0&&phase<brakeAt+slideTime&&station.center.z*m_eye.z>0;
                const double driftPhase=(phase-brakeAt)/slideTime;
                const float steer=rolling?float(-24*ease((driftPhase+.10)/.25)+42*ease((driftPhase-.23)/.36)-18*ease((driftPhase-.63)/.33)):0;
                for(int i=0;i<4;++i){
                    const QVector3D hub(i%2?-.93f:.93f,.475f,i<2?1.55f:-1.70f);
                    auto wheel=model;wheel.translate(hub);
                    if(i<2)wheel.rotate(steer,0,1,0);
                    const float roll=rolling?std::min(0.f,car.z+(i<2?1.2f:7.f)):0.f;
                    wheel.rotate(roll*180.f/(float(fps::Pi)*.475f),1,0,0);
                    wheel.translate(-hub-QVector3D(32.5f,0,-72));
                    draw(QString("field_wheel%1").arg(i),wheel,{1,1,1});
                }
            }
        }
        if(glass){glDepthMask(GL_TRUE);glDisable(GL_BLEND);}
    }
    void draw(const QString &name, const QMatrix4x4 &model, const QVector3D &tint, float glow = 0) {
        const auto range = m_ranges.at(name);
        if(m_shadowPass)m_shadowProgram.setUniformValue("model",model);
        else {
            m_program.setUniformValue("model", model);
            m_program.setUniformValue("normalMatrix", model.normalMatrix());
            m_program.setUniformValue("tint", tint);
            m_program.setUniformValue("glow", glow);
            m_program.setUniformValue("contactShadow",name=="contact_shadow"?1.f:0.f);
            m_program.setUniformValue("scenery",name=="scene"||name=="district_house"||name=="industrial_door"||name.startsWith("field_")?1.f:0.f);
        }
        auto cells=m_spatialRanges.find(name);
        if(cells!=m_spatialRanges.end() && m_worldVpValid && !m_disableSpatialCulling) {
            const auto clip=m_worldVp*model;
            for(const auto &cell:cells->second) {
                bool visible=true;
                for(int axis=0;axis<3 && visible;++axis)for(int sign:{-1,1}) {
                    const QVector4D p=clip.row(3)+float(sign)*clip.row(axis);
                    const float support=std::abs(p.x())*cell.extent.x()+std::abs(p.y())*cell.extent.y()+std::abs(p.z())*cell.extent.z();
                    if(QVector3D::dotProduct(p.toVector3D(),cell.center)+p.w()+support<-.02f){visible=false;break;}
                }
                if(visible)glDrawArrays(GL_TRIANGLES,cell.range.first,cell.range.count);
            }
        } else glDrawArrays(GL_TRIANGLES, range.first, range.count);
    }

    QOpenGLContext *renderContext() const {
        return m_headlessContext?m_headlessContext.get():QOpenGLWindow::context();
    }
    void makeRenderCurrent(){
        if(m_headlessContext){
            if(!m_headlessContext->makeCurrent(m_headlessSurface.get()))qFatal("STREAM_HEADLESS_MAKE_CURRENT_ERROR");
        }else QOpenGLWindow::makeCurrent();
    }
    void doneRenderCurrent(){
        if(m_headlessContext)m_headlessContext->doneCurrent();else QOpenGLWindow::doneCurrent();
    }
    GLuint baseFramebuffer() const {return m_headlessContext?0:QOpenGLWindow::defaultFramebufferObject();}

    int activeRenderInterval() const {return m_offscreenRender?2:m_renderIntervalMs;}

    GLuint renderFramebuffer() const {
        return m_streamPass&&m_streamTarget?m_streamTarget->handle():baseFramebuffer();
    }

    void renderStreamFrame(){
        if(!m_ready||!renderContext())return;
        const double now=m_wall.nsecsElapsed()/1e6;
        const double interval=m_remoteTest&&m_remoteTest->input?1000./m_remoteTest->fps:250.;
        if(now<m_nextStreamPaint)return;
        if(m_nextStreamPaint<=0)m_nextStreamPaint=now;
        m_nextStreamPaint=std::max(m_nextStreamPaint+interval,now-interval);
        makeRenderCurrent();
        const QSize size(int(width()*devicePixelRatio()),int(height()*devicePixelRatio()));
        if(!m_streamTarget||m_streamTarget->size()!=size){
            QOpenGLFramebufferObjectFormat format;format.setAttachment(QOpenGLFramebufferObject::CombinedDepthStencil);
            m_streamTarget=std::make_unique<QOpenGLFramebufferObject>(size,format);
            if(!m_streamTarget->isValid())qFatal("STREAM_FBO_ERROR");
            qInfo("STREAM_RENDER_TARGET offscreen=%dx%d",size.width(),size.height());
        }
        m_streamTarget->bind();m_streamPass=true;
        paintGL();
        m_streamPass=false;glBindFramebuffer(GL_FRAMEBUFFER,baseFramebuffer());
        doneRenderCurrent();
    }

    void tick() {
        if(m_duelSlot){const int interval=m_remoteTest&&m_remoteTest->input?activeRenderInterval():250;
            if(m_driver.interval()!=interval)m_driver.setInterval(interval);}
        QElapsedTimer tickTimer;
        if (m_measuring)
            tickTimer.start();
        const double elapsed = m_clock.restart() / 1000.;
        const float doorTarget = m_session.map().doorOpen ? 1.f : 0.f;
        m_doorAmount += std::clamp(doorTarget - m_doorAmount,
                                   float(-elapsed * 4.8), float(elapsed * 4.8));
        if(m_duelSlot && m_session.online()){
            const bool selected=m_remotePresent&&!lobby;
            const bool ready=selected&&!entering();
            const int state=ready?3:selected?2:m_remotePresent?1:0;
            if(state!=m_lastPresence||m_presenceReport.elapsed()>=500){
                m_session.setPresence(ready,selected,m_remotePresent);
                m_lastPresence=state;m_presenceReport.restart();
            }
        }
        if(m_duelSlot&&!m_districtPreview){if(const auto *p=m_session.local();p && p->spawnSerial!=m_lastSpawnSerial){m_lastSpawnSerial=p->spawnSerial;m_yaw=p->yaw;m_pitch=p->pitch;m_aimToggled=false;}}
        if (!m_duelSlot && m_started && m_session.haveState() && m_session.view().phase == fps::Phase::Finished) {
            m_started = false;
        }
        if (!entering() && !m_duelSlot && !m_started && m_session.online() && m_session.haveState()) {
            m_session.request("start");
            m_started = true;
        }
        fps::Command input;
        input.yaw = m_yaw;
        input.pitch = m_pitch;
        syncLoadout();
        input.melee=m_blade;
        input.weapon = m_selectedWeapon;
        const bool controlsActive = m_captured && m_session.view().phase == fps::Phase::Running;
        if(m_blade || !fps::supportsAim(m_selectedWeapon)){m_aimToggled=false;m_aim.reset();}
        const bool aimRequested = !holding()&&!m_blade && controlsActive && fps::supportsAim(m_selectedWeapon) &&
                                  (m_aimToggled || m_keys.contains(Qt::Key_Shift));
        m_aim.update(aimRequested, m_selectedWeapon, elapsed);
        if (controlsActive) {
            input.forward = int(m_keys.contains(Qt::Key_W)) - int(m_keys.contains(Qt::Key_S));
            input.strafe = int(m_keys.contains(Qt::Key_D)) - int(m_keys.contains(Qt::Key_A));
            const double length = std::hypot(input.forward, input.strafe);
            if (length > 1) {
                input.forward /= length;
                input.strafe /= length;
            }
            input.fire = m_fire;
            input.primaryPressed=m_blade ? m_bladePressed : m_fire&&!m_previousFire;
            input.primaryReleased=m_blade ? m_bladeReleased : !m_fire&&m_previousFire;
            input.skills=hot;
            if(holding()){input.primaryPressed=pressEdge;input.primaryReleased=releaseEdge;input.fire=false;input.scoped=m_keys.contains(Qt::Key_Shift)&&(!m_session.local()||m_session.local()->cast<=0);}
            input.jump = m_keys.contains(Qt::Key_Space);
            input.reload = !m_blade && m_keys.contains(Qt::Key_R);
            input.scoped = aimRequested;
        }
        if (m_benchmarkSeconds > 0 && m_session.haveState() &&
            m_session.view().phase == fps::Phase::Running) {
            if (m_benchmarkFire)
                input.fire = true;
            if (m_benchmarkMove) {
                input.forward = 1.;
                input.strafe = .65;
            }
        }
        m_bladePressed=m_bladeReleased=false;
        input.cancelSkill=cancel;cancel=false;hot={};pressEdge=releaseEdge=false;m_previousFire=m_fire;
        if(input.fire && !m_blade && !holding() && boardFresh() && m_session.local() && m_session.local()->hp>0){
            lockResult.apply(input,m_streamPanel.mode,m_streamPanel.smooth?1-std::exp(-28*elapsed):1.);
            m_yaw=input.yaw;m_pitch=input.pitch;
            if(input.primaryPressed)qInfo("ASSIST_FIRE mode=%d yaw=%.2f pitch=%.2f kind=%d hits=%llu",m_streamPanel.mode,input.yaw,input.pitch,input.boardKind,(unsigned long long)m_session.local()->hits);
        }
        if(input.primaryReleased)randomZone=QRandomGenerator::global()->bounded(2);
        m_session.advance(std::min(.1, elapsed), input);
        if(m_remoteTest)if(auto p=m_session.local()){
            static QString last;
            auto v=QString("%1 %2 %3 %4 %5 %6").arg(gearName(p->skills[1]),gearName(p->skills[0]),gearName(p->heldSkill)).arg(p->primed).arg(p->throws).arg(p->shots);
            if(v!=last){qInfo().noquote()<<"THROW_CHECK"<<v;last=v;}
        }
        if (m_session.haveState()) {
            m_maxBenchmarkTraces = std::max(m_maxBenchmarkTraces, int(m_session.view().traces.size()));
            m_maxBenchmarkBullets = std::max(m_maxBenchmarkBullets, int(m_session.view().bullets.size()));
        }
        if (m_session.view().phase != fps::Phase::Paused)
          for(const auto &[id,player]:m_session.view().players)
          {
            auto &a=peerAim[id];
            if(a.serial!=player.spawnSerial||player.hp<=0){a={};a.serial=player.spawnSerial;}
            float target=player.scoped&&!player.melee&&fps::supportsAim(player.weapon)?1.f:0.f;
            float dt=float(std::clamp(elapsed,0.,.1));
            a.rise+=std::clamp(target-a.rise,-7.f*dt,6.f*dt);
            a.pitch+=(std::clamp(float(player.pitch),-70.f,70.f)-a.pitch)*(1.f-std::exp(-25.f*dt));
            m_worldLocomotion[id].update(qv(player.position),float(player.yaw),player.grounded,player.hp>0,
                player.spawnSerial,float(std::clamp(elapsed,0.,.1)),m_session.view().phase==fps::Phase::Running,
                float(player.verticalVelocity),float(player.jumpLoad));
          }

        if(m_offscreenRender)renderStreamFrame();else update();
        if (tickTimer.isValid())
            m_tickMs.push_back(tickTimer.nsecsElapsed() / 1000000.0);
    }

    void captureInput() {
        if (entering() || m_remoteTest || m_settingsOpen || m_captured || m_localMouse.pending()) return;
        requestActivate();
        m_localMouse.capture(quintptr(winId()), m_mouseToken);
    }
    void releaseInput() {
        m_localMouse.release();
        m_captured = false;
        unsetCursor();
        resetPrimary();
        m_aimToggled = false;
        m_localRightDown=false;
        m_keys.clear();
    }
    void warpCenter() {
        m_warpPending = true;
        QCursor::setPos(mapToGlobal(QPoint(width() / 2, height() / 2)));
    }

    void report() {
        auto paints = m_paintMs;
        auto intervals = m_intervals;
        auto ticks = m_tickMs;
        std::sort(paints.begin(), paints.end());
        std::sort(intervals.begin(), intervals.end());
        std::sort(ticks.begin(), ticks.end());
        const auto p99 = [](const QVector<double> &values) {
            return values.isEmpty() ? 0. : values[int(std::llround((values.size() - 1) * .99))];
        };
        double paintTotal = 0, intervalTotal = 0, tickTotal = 0;
        for (double value : paints)
            paintTotal += value;
        for (double value : intervals)
            intervalTotal += value;
        for (double value : ticks)
            tickTotal += value;
        const double elapsed = m_measure.elapsed() / 1000.;
        QTextStream(stdout)
            << "DIRECT_CLIENT_BENCH renderer=" << m_renderer << " frames=" << m_benchmarkFrames
            << " elapsed_s=" << QString::number(elapsed, 'f', 3)
            << " fps=" << QString::number(m_benchmarkFrames / elapsed, 'f', 3)
            << " paint_avg_ms="
            << QString::number(paintTotal / std::max<qsizetype>(1, paints.size()), 'f', 3)
            << " paint_p99_ms=" << QString::number(p99(paints), 'f', 3)
            << " frame_interval_avg_ms="
            << QString::number(intervalTotal / std::max<qsizetype>(1, intervals.size()), 'f', 3)
            << " frame_interval_p99_ms=" << QString::number(p99(intervals), 'f', 3)
            << " tick_avg_ms="
            << QString::number(tickTotal / std::max<qsizetype>(1, ticks.size()), 'f', 3)
            << " tick_p99_ms=" << QString::number(p99(ticks), 'f', 3)
            << " render_timer_ms=" << m_renderIntervalMs
            << " auto_fire=" << (m_benchmarkFire ? 1 : 0)
            << " auto_move=" << (m_benchmarkMove ? 1 : 0)
            << " max_traces=" << m_maxBenchmarkTraces
            << " max_bullets=" << m_maxBenchmarkBullets
            << " rtt_ms=" << QString::number(m_session.rtt(), 'f', 3) << '\n';
    }

    int m_benchmarkSeconds = 0;
    int m_renderIntervalMs = 8;
    bool m_ready = false, m_started = false, m_captured = false, m_warpPending = false, m_fire = false;
    bool m_aimToggled = false, m_simpleHands = false, m_dmaEnabled = false;
    bool m_settingsOpen = false;
    bool m_benchmarkFire = false, m_benchmarkMove = false;
    bool m_districtPreview = false;
    bool m_remoteRight = false, m_previousFire = false;
    bool m_bladePressed = false, m_bladeReleased = false;
    // Preserve quick down/up pairs, including a re-click between render ticks.
    void setPrimary(bool down) {
        if(down!=m_fire){pressEdge|=down;releaseEdge|=!down;}
        if (m_blade && down != m_fire) {
            // Only the final 100 ms of a linkable stroke may latch a fresh press.
            // Still track the physical button so holding cannot re-trigger.
            const auto *shown = m_session.local();
            const bool swinging = shown && shown->meleeAttacking &&
                shown->meleeTime + 1e-9 + (shown->meleeStage<2?fps::MeleeEarlySeconds:0.) < fps::meleeDuration(shown->meleeStage);
            m_bladePressed |= down && !swinging;
            m_bladeReleased |= !down;
        }
        m_fire = down;
    }
    void resetPrimary() { if(holding())cancel=true;hot={};pressEdge=releaseEdge=false;
        m_fire = m_bladePressed = m_bladeReleased = false;
    }
    int m_duelSlot=0,m_lastPresence=-1;
    bool m_dmaAllowed=true,m_remotePresent=false;
    fps::Id m_lastSpawnSerial=0;
    QElapsedTimer m_presenceReport;
    fps::RelativeMouse m_localMouse;
    QString m_mouseToken;
    bool m_localRightDown=false;
    int m_localMotionEvents=0;
    std::unique_ptr<RemoteRenderTest> m_remoteTest;
    bool m_offscreenRender=streamEnabled()&&qEnvironmentVariableIntValue("FPS_STREAM_OFFSCREEN")!=0;
    bool m_streamPass=false;
    double m_nextStreamPaint=0;
    std::unique_ptr<QOpenGLFramebufferObject> m_streamTarget;
    StreamSettingsPanel m_streamPanel;
    boardaim::Result lockResult;
    int randomZone=1;
    bool boardFresh()const{return m_dmaEnabled && m_dmaActive && lockResult.kind && lastRaster.isValid() && lastRaster.elapsed()<110 && m_dmaSocket.state()==QLocalSocket::ConnectedState;}
    QString m_remoteHost;
    quint16 m_remotePort=0;
    std::deque<std::uint32_t> outstanding;
    bool m_dmaActive = false, m_worldVpValid = false;
    bool m_viewMuzzleValid = false;
    QPointF m_viewMuzzleScreen;
    bool m_dualActive=false;
    fps::visual::ShotEffects m_shotEffects;
    std::array<QPointF,2> m_dualMuzzleScreens;
    std::array<bool,2> m_dualMuzzleReady{false,false};
    double m_yaw = 0, m_pitch = 0, m_displayFps = 0;
    float m_doorAmount = 0;
    double m_sensitivity = DefaultSensitivity, m_verticalScale = DefaultVerticalScale, m_fov = 78.;
    int m_displayFrames = 0, m_benchmarkFrames = 0;
    int m_maxBenchmarkTraces = 0, m_maxBenchmarkBullets = 0;
    bool m_measuring = false;
    qint64 m_lastPaintNs = 0;
    QString m_renderer;
    QString m_hudText;
    QStaticText m_hudStatic;
    fps::Session m_session;
    fps::WeaponKind m_selectedWeapon = fps::WeaponKind::Pistol;
    fps::visual::AimTransition m_aim;
    // Declared before GL resources so the context outlives their destructors.
    std::unique_ptr<QOffscreenSurface> m_headlessSurface;
    std::unique_ptr<QOpenGLContext> m_headlessContext;
    std::map<fps::Id,fps::visual::Locomotion> m_worldLocomotion;
    std::array<std::unique_ptr<QOpenGLTexture>,3> m_weaponTextures;
    bool m_weaponAtlasReady=false;
    fps::visual::WeaponAsset m_rifle;
    QStringList m_characterDirectories, m_characterLabels;
    int m_characterIndex = 0, m_pendingCharacterIndex = -1;
    fps::Vec3 m_eye{};
    QMatrix4x4 m_worldVp;
    std::map<QString, Range> m_ranges;
    std::map<QString,std::vector<SpatialRange>> m_spatialRanges;
    bool m_disableSpatialCulling=qEnvironmentVariableIntValue("FPS_DIRECT_DISABLE_CULLING")!=0;
    GLuint m_materialTexture=0,m_shadowTexture=0,m_shadowFbo=0;
    GLuint m_sceneMaps[2]{};bool m_sceneMapsReady=false;
    std::unique_ptr<QOpenGLTexture> m_skyTexture;
    bool m_shadowPass=false,m_shadowAvailable=false;
    bool m_shadowNoVehicles=false;
    float m_shadowDoorAmount=-10;
    QMatrix4x4 m_sunVp;
    QOpenGLShaderProgram m_skyProgram;
    QOpenGLShaderProgram m_shadowProgram;
    QOpenGLShaderProgram m_program;
    QOpenGLBuffer m_buffer{QOpenGLBuffer::VertexBuffer};
    QOpenGLVertexArrayObject m_vao;
    QSet<int> m_keys;
    QLocalSocket m_dmaSocket;
    QByteArray m_dmaRx;
    std::vector<DmaOverlayEnemy> m_dmaEnemies;
    std::uint32_t m_osdTag=0,m_dmaSequence = QRandomGenerator::global()->generate(), m_dmaLastSequence = 0;
    int m_dmaSubmittedEnemies = 0;
    QTimer m_driver;
    QElapsedTimer m_clock, m_wall, m_measure, m_displayClock, m_dmaReconnect;
    QVector<double> m_paintMs, m_intervals, m_tickMs;
};
} // namespace

int main(int argc, char **argv) {
    Q_INIT_RESOURCE(mouse_bridge);
    QSurfaceFormat format;
    format.setRenderableType(QSurfaceFormat::OpenGL);
    format.setVersion(3, 3);
    format.setProfile(QSurfaceFormat::CoreProfile);
    format.setDepthBufferSize(24);
    format.setSwapInterval(0);
    QSurfaceFormat::setDefaultFormat(format);
    QApplication app(argc, argv);
    QCommandLineParser parser;
    parser.addHelpOption();
    parser.addOption({"benchmark-seconds", "Run automated benchmark and exit", "seconds", "0"});
    parser.addOption({"server", "External server host; omit for embedded server", "host"});
    parser.addOption({"port", "External server TCP port", "port", "45455"});
    parser.process(app);
    bool ok = false;
    const int benchmarkSeconds = parser.value("benchmark-seconds").toInt(&ok);
    if (!ok || benchmarkSeconds < 0 || benchmarkSeconds > 120)
        return 2;
    bool portOk = false;
    const int requestedPort = parser.value("port").toInt(&portOk);
    if (!portOk || requestedPort < 1 || requestedPort > 65535)
        return 2;
    const QString externalHost = parser.value("server").trimmed();
    const bool threadedServer = qEnvironmentVariableIntValue("FPS_DIRECT_SERVER_THREAD") != 0;
    QThread serverThread;
    std::unique_ptr<fps::Server> mainThreadServer;
    fps::Server *server = nullptr;
    quint16 serverPort = 0;
    QString serverError;
    bool serverListening = false;
    if (!externalHost.isEmpty()) {
        serverListening = true;
        serverPort = quint16(requestedPort);
    } else if (threadedServer) {
        auto map = qEnvironmentVariableIntValue("FPS_DIRECT_LONG_MAP") ? fps::Map::industrialRoad() : fps::Map::industrialOutpost();
        if(qEnvironmentVariableIntValue("FPS_OSD_TRAINING")) map.targets={{25,0,-100},{27,0,-100},{33,0,-100},{35,0,-100}};
        if (map.underpass && qEnvironmentVariableIntValue("FPS_LOCAL_TOWER_START"))
            map.spawns = {{3.8,0,-46}};
        if (qEnvironmentVariableIntValue("FPS_DIRECT_INSPECT_REAR") != 0)
            map.spawns = {{2, 0, -7}};
        if (qEnvironmentVariableIntValue("FPS_DIRECT_INSPECT_LEFT") != 0)
            map.spawns = {{-14,0,11}};
        const int windowInspection=qEnvironmentVariableIntValue("FPS_DIRECT_INSPECT_WINDOWS");
        if (windowInspection)
            map.spawns={windowInspection==2 ? fps::Vec3{0,0,3} : windowInspection==3 ? fps::Vec3{8,0,4} : fps::Vec3{0,0,10}};
        server = new fps::Server(180, fps::MaxPlayers, map);
        server->moveToWorkerThread(&serverThread);
        serverThread.start();
        QMetaObject::invokeMethod(
            server,
            [&] {
                serverListening = server->listen(0, QHostAddress::LocalHost);
                serverPort = server->port();
                serverError = server->error();
            },
            Qt::BlockingQueuedConnection);
    } else {
        auto map = qEnvironmentVariableIntValue("FPS_DIRECT_LONG_MAP") ? fps::Map::industrialRoad() : fps::Map::industrialOutpost();
        if(qEnvironmentVariableIntValue("FPS_OSD_TRAINING")) map.targets={{25,0,-100},{27,0,-100},{33,0,-100},{35,0,-100}};
        if (map.underpass && qEnvironmentVariableIntValue("FPS_LOCAL_TOWER_START"))
            map.spawns = {{3.8,0,-46}};
        if (qEnvironmentVariableIntValue("FPS_DIRECT_INSPECT_REAR") != 0)
            map.spawns = {{2, 0, -7}};
        if (qEnvironmentVariableIntValue("FPS_DIRECT_INSPECT_LEFT") != 0)
            map.spawns = {{-14,0,11}};
        const int windowInspection=qEnvironmentVariableIntValue("FPS_DIRECT_INSPECT_WINDOWS");
        if (windowInspection)
            map.spawns={windowInspection==2 ? fps::Vec3{0,0,3} : windowInspection==3 ? fps::Vec3{8,0,4} : fps::Vec3{0,0,10}};
        mainThreadServer = std::make_unique<fps::Server>(180, fps::MaxPlayers, map);
        server = mainThreadServer.get();
        serverListening = server->listen(0, QHostAddress::LocalHost);
        serverPort = server->port();
        serverError = server->error();
    }
    if (!serverListening) {
        QTextStream(stderr) << serverError << '\n';
        if (threadedServer) {
            QMetaObject::invokeMethod(server, [server] { delete server; }, Qt::BlockingQueuedConnection);
            serverThread.quit();
            serverThread.wait();
        }
        return 1;
    }
    DirectClient window(externalHost.isEmpty() ? QStringLiteral("127.0.0.1") : externalHost,
                        serverPort, benchmarkSeconds);
    const QString capturePath = qEnvironmentVariable("FPS_DIRECT_CAPTURE_PATH").trimmed();
    if(streamEnabled()){
        const int w=qEnvironmentVariableIntValue("FPS_STREAM_WIDTH");
        const int h=qEnvironmentVariableIntValue("FPS_STREAM_HEIGHT");
        const QSize streamSize(w>0?w:1280,h>0?h:720);
        window.setMinimumSize(streamSize);window.setMaximumSize(streamSize);window.resize(streamSize);
        if(qEnvironmentVariableIntValue("FPS_STREAM_OFFSCREEN")!=0){
            if(!window.startWindowless())return 4;
        }else window.show();
    } else if (capturePath.isEmpty()) {
        if(qEnvironmentVariableIntValue("FPS_LOCAL_WINDOWED")) { window.resize(1600,900); window.show(); }
        else window.showFullScreen();
    } else {
        window.resize(1280, 720);
        window.show();
        bool captureDelayOk = false;
        const int requestedCaptureDelay =
            qEnvironmentVariableIntValue("FPS_DIRECT_CAPTURE_DELAY_MS", &captureDelayOk);
        const int captureDelay = captureDelayOk ? std::clamp(requestedCaptureDelay, 500, 10000) : 1800;
        QTimer::singleShot(captureDelay, &window, [&window, capturePath] {
            const bool saved = window.grabFramebuffer().save(capturePath);
            QTextStream(stdout) << (saved ? "DIRECT_CAPTURE_SAVED " : "DIRECT_CAPTURE_FAILED ")
                                << capturePath << '\n';
            QCoreApplication::exit(saved ? 0 : 3);
        });
    }
    const int result = app.exec();
    if (threadedServer && externalHost.isEmpty()) {
        QMetaObject::invokeMethod(server, [server] { delete server; }, Qt::BlockingQueuedConnection);
        serverThread.quit();
        serverThread.wait();
    }
    return result;
}





