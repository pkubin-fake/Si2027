#pragma once
#include "melee.h"
#include "skills.h"
#include "weapons.h"
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <map>
#include <optional>
#include <random>
#include <set>
#include <string>
#include <vector>

namespace fps {
constexpr double Step = 1.0 / 60.0;
constexpr double EyeHeight = 1.62;
constexpr double PlayerRadius = 0.32;
constexpr double PlayerHeight = 1.8;
constexpr double Speed = 4.8;
constexpr double Gravity = 18.0;
// Player-only arc. A level jump reaches the apex after 24 simulation ticks.
constexpr double PlayerGravity = 9.81;
constexpr double JumpSpeed = PlayerGravity * (24 * Step);
constexpr double JumpLoadDuration = 9 * Step;
constexpr double LeanDistance = .48;
constexpr double LeanAngle = 18;
constexpr double LeanRate = 6;
constexpr double HeadRadius = .16;
constexpr double LeanPivot = .82;
constexpr double Pi = 3.14159265358979323846;
constexpr std::size_t MaxPlayers = 4;
inline bool validAppearanceId(const std::string &id) {
    return id.empty() || (id.size() == 64 && std::all_of(id.begin(), id.end(), [](char c) {
                              return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f');
                          }));
}
using Id = std::uint64_t;
struct Vec3 {
    double x = 0, y = 0, z = 0;
    Vec3 operator+(Vec3 v) const { return {x + v.x, y + v.y, z + v.z}; }
    Vec3 operator-(Vec3 v) const { return {x - v.x, y - v.y, z - v.z}; }
    Vec3 operator*(double k) const { return {x * k, y * k, z * k}; }
    double length() const { return std::sqrt(x * x + y * y + z * z); }
};
inline double dot(Vec3 a, Vec3 b) {
    return a.x * b.x + a.y * b.y + a.z * b.z;
}
inline Vec3 unit(Vec3 p) {
    const auto n = p.length();
    return n > 1e-9 ? p * (1 / n) : Vec3{};
}
inline Vec3 direction(double yaw, double pitch) {
    const double y = yaw * Pi / 180, p = pitch * Pi / 180;
    return {std::sin(y) * std::cos(p), std::sin(p), -std::cos(y) * std::cos(p)};
}
struct Box {
    Vec3 center, size;
};
// The two northern warehouses clear the four yard lights and outdoor
// crate rows. Keep the eastern rubble clear of the long-map road fence too.
inline const std::array<Vec3, 3> OutpostHouseOffsets{{{-22,0,-29}, {18,0,-29}, {0,0,24}}};
// Top-down overview: screen left is -Z, screen top is +X.
struct FieldStation { Vec3 center; double yaw; };
inline constexpr double GateStopZ = 26.;
inline constexpr double gateYaw(double z){return z<0 ? -170. : 10.;}
inline const std::array<FieldStation,2> FieldStations{{{{30,0,-GateStopZ},0},{{-30,0,GateStopZ},180}}};
struct Map {
    double width = 96, depth = 112;
    std::vector<Box> walls;
    std::vector<Vec3> spawns;
    std::vector<Vec3> targets;
    int interactiveDoorWall = -1;
    bool doorOpen = false;
    bool randomSpawns = false; // Training uses random ground spawns; custom test maps may use anchors.
    bool underpass = false;
    // The road deck spans the middle of the excavation. Its actual ceiling,
    // treads and side walls are in walls, shared by server and prediction.
    double terrainBase(Vec3 p) const {
        if (!underpass) return 0.;
        const double x = std::abs(p.x);
        if (x <= 2.) return std::abs(p.z) <= 56. ? -3.2 : 0.;
        const double first = p.x < 0 ? -34. : 18., last = p.x < 0 ? -14. : 35.;
        if (x <= 7. && p.z >= first-1.6 && p.z <= last+1.6) return -3.2;
        return x <= 13. && (std::abs(p.z-first) <= 1.6 || std::abs(p.z-last) <= 1.6) ? -3.2 : 0.;
    }
    bool duel = false; // Server-owned 1v1 spawn/round policy.
    bool supply = false;
    void installTables();
    static Map training();
    static Map industrialOutpost();
    static Map industrialRoad();
};
struct Command {
    Id seq = 0;
    double strafe = 0, forward = 0, yaw = 0, pitch = 0;
    bool fire = false, jump = false;
    double lean = 0; // -1: left, +1: right, 0: upright.
    WeaponKind weapon = WeaponKind::Rifle;
    bool reload = false, scoped = false;
    SkillTriggers skills{}; // One-shot pulses; Session latches until a simulation tick.
    bool primaryPressed = false, primaryReleased = false, cancelSkill = false;
    bool melee = false; // Independent equipment mode; four gun kinds and magazines remain unchanged.
    bool loadJump = false;
    Id boardId=0; int boardKind=0; // Optional anticipation for animated clients. Legacy commands keep instantaneous impulses.
};
struct Player {
    Id id = 0, ack = 0, shots = 0, hits = 0, kills = 0;
    std::string name;
    Vec3 position;
    double yaw = 0, pitch = 0, cooldown = 0;
    double verticalVelocity = 0;
    bool grounded = true, jumpHeld = false;
    double jumpLoad = 0; // Elapsed grounded preparatory time, seconds.
    double lean = 0;
    WeaponKind weapon = WeaponKind::Rifle;
    std::array<Magazine, WeaponCount> magazines = freshMagazines();
    bool scoped = false;
    bool melee = false, meleeAttacking = false;
    Id meleeSerial = 0;
    int meleeStage = 0;
    double meleeTime = 0;
    // Second-cut endpoint contribution at a first/third cut's entry. A third
    // click during return starts from this exact visible weight, not a full
    // stale endpoint. Cosmetic only; never a damage multiplier.
    double meleeEntryLift = 0;
    HitPart lastHitPart = HitPart::None;
    double lastDamage = 0;
    Id headshots = 0;
    int coins = 10;
    SkillLoadout skills{};
    std::set<std::string> ownedSkills;
    std::map<std::string, double> skillCooldowns;
    Id throws = 0; double cast=0, blind=0, equipAge=0, pullAge=0;
    int variant=0; bool low=false;
    double windup()const{return low?(variant==2?.222:variant==4?.145:variant==3?.20:.18):variant==2?.26:variant==3?.235:variant==4?.16:.21;}
    double finish()const{return low?(variant==2?.47:variant==4?.32:variant==3?.425:.39):variant==2?.55:variant==3?.48:variant==4?.34:.45;}
    std::string heldSkill;
    bool primed = false, suppressFire = false;
    double heldFuse = 0, hp = 100, respawn = 0;
    Id deaths = 0;
    Vec3 spawn;
    Id spawnSerial = 0, damageSerial = 0;
    double lastDamageTaken = 0;
    std::array<WeaponKind,2> primary{WeaponKind::Count,WeaponKind::Count};
    bool owns(WeaponKind k) const {
        return validWeapon(int(k)) && (k==WeaponKind::Pistol || primary[0]==k || primary[1]==k);
    }
    std::string appearance; // Empty = base model; otherwise SHA256 of a local character GLB. Never a path.
};
inline constexpr std::array<WeaponKind,3> TableOrder{WeaponKind::Sniper,WeaponKind::Rifle,WeaponKind::Smg};
struct TableFocus {
    int table=-1, pick=-1;
    double distance=3.;
};
// Spawn tables are the final static boxes. The renderer, interaction and
// movement solver all use the same coordinates, including custom spawns.
inline Vec3 tablePoint(const Box &box,int i) {
    return box.center+Vec3{(i-1)*.79,.49,0};
}
inline TableFocus tableFocus(const Map &m,Vec3 feet,double yaw,double pitch) {
    TableFocus result;
    if(!m.supply)return result;
    const Vec3 eye=feet+Vec3{0,EyeHeight,0},look=direction(yaw,pitch);
    double best=.971;
    for(size_t j=m.walls.size()-m.spawns.size();j<m.walls.size();++j) {
        const auto &box=m.walls[j];
        for(int i=0;i<3;++i) {
            auto d=tablePoint(box,i)-eye;
            if(d.length()>2.85 || std::abs(feet.y)>.55)continue;
            const double score=dot(unit(d),look);
            if(score>best){best=score;result={int(j),i,d.length()};}
        }
    }
    return result;
}
struct Target {
    Id id = 0;
    Vec3 position;
    double hp = 100, respawn = 0;
};
inline constexpr double TraceRetentionSeconds = .16;
struct Trace {
    Id id = 0, owner = 0;
    Vec3 from, to;
    double life = TraceRetentionSeconds;
    bool hit = false;
    WeaponKind weapon = WeaponKind::Rifle;
    HitPart part = HitPart::None;
    double damage = 0;
};
struct Bullet {
    Id id = 0, owner = 0;
    WeaponKind weapon = WeaponKind::Rifle;
    Vec3 position, ray;
    double remaining = 120;
    Id boardId=0; int boardKind=0;
};
struct Hitbox {
    Box box;
    HitPart part = HitPart::None;
};
constexpr double ThrowableRadius = .11;
// Projectiles may fly over the arena wall, but never simulate unbounded space.
constexpr double ThrowableMargin = 240;
struct Throwable {
    Id id = 0, owner = 0;
    std::string skill;
    Vec3 position, velocity;
    double fuse = 0;
    bool resting = false; bool firstImpactSeen=false;
};
struct SkillField {
    Id id = 0, owner = 0;
    std::string skill;
    Vec3 position;
    double radius = 0, life = 0, duration = 0;
    SkillEffect effect = SkillEffect::Smoke;
};
double fieldRadius(const SkillField &);
bool smokeOccludes(const std::vector<SkillField> &, Vec3 from, Vec3 to);
std::vector<Hitbox> targetHitboxes(Vec3 feet);
std::vector<Hitbox> playerHitboxes(const Player &);
struct ThrowPreview {
    std::vector<Vec3> points;
    std::optional<Vec3> landing;
    double landingSeconds = 0;
    double seconds = 0;
    bool explosion = false, clipped = false;
};
struct Snapshot;
struct ThrowPlan {
    Vec3 origin, velocity, target;
    double flightSeconds = 0;
};
// Shared by the server launch and the client preview; cooking never changes velocity.
ThrowPlan planThrow(const Map &, const Snapshot &, const Player &, const SkillSpec &);
ThrowPreview predictThrow(const Map &, const Snapshot &, const Player &, const SkillSpec &);
enum class Phase { Ready, Running, Paused, Finished };
struct Impact {
 Id serial,owner,victim;
 Vec3 point,ray;
 HitPart part;
 double damage;
 bool dummy,kill;
 double life=.38;
};
struct Snapshot {
    std::vector<Impact> impacts;
    Id serial = 0, tick = 0;
    Phase phase = Phase::Ready;
    double remaining = 180;
    std::map<Id, Player> players;
    std::vector<Target> targets;
    std::vector<Trace> traces;
    std::vector<Bullet> bullets;
    std::vector<Throwable> throwables;
    std::vector<SkillField> fields;
};
// A miss is represented by nullopt, including a box entirely behind the eye.
std::optional<double> rayBox(Vec3 origin, Vec3 ray, Box box, double limit = 100);
Vec3 rightDirection(double yaw);
double constrainedLean(const Map &map, Vec3 feet, double yaw, double lean);
Vec3 eyePosition(const Map &map, const Player &player);
Vec3 move(const Map &map, Vec3 feet, const Command &command, double seconds = Step);
void simulateMovement(const Map &map, Player &player, const Command &command, double seconds = Step);
class World {
  public:
    explicit World(Map map = Map::training(), double duration = 180, std::size_t capacity = MaxPlayers,
                   SkillCatalog skills = defaultSkills(), std::uint32_t spawnSeed = std::random_device{}());
    const Map &map() const { return m_map; }
    const Snapshot &state() const { return m_state; }
    double duration() const { return m_duration; }
    std::size_t capacity() const { return m_capacity; }
    const SkillCatalog &skills() const { return m_skills; }
    bool configureSkills(Id player, const SkillLoadout &, std::string &message);
    bool setAppearance(Id player, const std::string &assetId);
    Id join(const std::string &name);
    Id claimDuelSlot(Id slot, const std::string &name);
    void leave(Id id);
    void acknowledge(Id id, Id sequence);
    void stop(Id id, Id sequence);
    bool interact(Id id);
    bool control(const std::string &command);
    bool setDuration(double seconds);
    void step(const std::map<Id, Command> &commands = {});

  private:
    void reset();
    Vec3 chooseSpawn(Id player);
    void placePlayer(Player &player);
    void shoot(Player &player,const Command&);
    void startReload(Player &player);
    void updateWeapon(Player &player, const Command &command);
    void updateMelee(Player &, const Command &);
    void advanceMelee();
    void cancelMelee(Player &);
    void advanceBullets();
    void updateSkills(Player &, const Command &);
    void advanceSkills();void pulse(const Throwable&,const SkillSpec&);
    void detonate(const Throwable &, const SkillSpec &);
    bool launchHeld(Player &);
    void dropHeld(Player &);
    void damagePlayer(Player &, double damage, Id owner, HitPart part = HitPart::None);
    Map m_map;
    Id impactCounter=0;
    void impact(Id owner,Id victim,bool dummy,Vec3 point,Vec3 ray,HitPart part,double damage,double hp){
        if(damage<=0)return;
        auto &q=m_state.impacts;
        if(q.size()>=64)q.erase(q.begin());
        q.push_back({++impactCounter,owner,victim,point,ray,part,damage,dummy,hp<=0});
    }
    Snapshot m_state;
    double m_duration;
    std::size_t m_capacity;
    SkillCatalog m_skills;
    std::mt19937 m_spawnRandom;
    Id m_nextPlayer = 1, m_nextBullet = 1;
    Id m_nextThrowable = 1, m_nextField = 1;
    Id m_nextMelee = 1;
    struct MeleeRuntime {
        int nextStage = 0;
        double comboRemaining = 0;
        bool pendingLink = false;

        std::set<Id> targets, players;
    };
    std::map<Id, MeleeRuntime> m_melee;
};
} // namespace fps
