#include "wire.h"
#include <QJsonArray>
#include <QCryptographicHash>
#include <QJsonDocument>
#include <QJsonParseError>
#include <limits>
#include <stdexcept>

namespace fps::wire {
namespace {
QJsonArray vec(Vec3 v) {
    return {v.x, v.y, v.z};
}
Vec3 readVec(const QJsonValue &v) {
    if (!v.isArray() || v.toArray().size() != 3)
        throw std::runtime_error("Invalid 3D vector");
    const auto a = v.toArray();
    for (const auto &n : a)
        if (!n.isDouble() || !std::isfinite(n.toDouble()) || std::abs(n.toDouble()) > 10000)
            throw std::runtime_error("Invalid 3D coordinate");
    return {a[0].toDouble(), a[1].toDouble(), a[2].toDouble()};
}
QJsonArray list(const std::vector<Vec3> &values) {
    QJsonArray a;
    for (auto v : values)
        a.append(vec(v));
    return a;
}
std::vector<Vec3> readList(const QJsonValue &v, int max) {
    if (!v.isArray() || v.toArray().size() > max)
        throw std::runtime_error("Invalid vector list");
    std::vector<Vec3> result;
    for (auto p : v.toArray())
        result.push_back(readVec(p));
    return result;
}
QJsonArray array(const QJsonObject &o, const char *key, int limit) {
    if (!o[key].isArray() || o[key].toArray().size() > limit)
        throw std::runtime_error("Invalid list");
    return o[key].toArray();
}
int integer(const QJsonObject &o, const char *key, int low, int high) {
    const double n = number(o, key, low, high);
    if (n != std::floor(n))
        throw std::runtime_error(std::string("Invalid integer: ") + key);
    return int(n);
}
} // namespace
double number(const QJsonObject &o, const char *key, double low, double high) {
    const auto v = o[key];
    const double n = v.toDouble(std::numeric_limits<double>::quiet_NaN());
    if (!v.isDouble() || !std::isfinite(n) || n < low || n > high)
        throw std::runtime_error(std::string("Invalid field: ") + key);
    return n;
}
QString id(Id n) {
    return QString::number(qulonglong(n));
}
Id readId(const QJsonValue &v) {
    bool ok = false;
    const Id n = v.toString().toULongLong(&ok);
    if (!v.isString() || !ok)
        throw std::runtime_error("Invalid ID");
    return n;
}
QByteArray frame(const QJsonObject &o) {
    const QByteArray body = QJsonDocument(o).toJson(QJsonDocument::Compact);
    const auto n = body.size();
    if (n < 1 || n > MaxFrame)
        throw std::runtime_error("Frame too large");
    QByteArray out(4, '\0');
    for (int i = 0; i < 4; ++i)
        out[i] = char((quint32(n) >> (24 - i * 8)) & 255);
    out.append(body);
    return out;
}
QVector<QJsonObject> Decoder::feed(const QByteArray &bytes) {
    m_buffer.append(bytes);
    if (m_buffer.size() > MaxFrame * 2 + 8)
        throw std::runtime_error("Receive buffer overflow");
    QVector<QJsonObject> result;
    while (m_buffer.size() >= 4) {
        quint32 n = 0;
        for (int i = 0; i < 4; ++i)
            n = (n << 8) | static_cast<unsigned char>(m_buffer[i]);
        if (n == 0 || n > quint32(MaxFrame))
            throw std::runtime_error("Invalid frame length");
        if (m_buffer.size() < qsizetype(n) + 4)
            break;
        QJsonParseError e;
        const auto doc = QJsonDocument::fromJson(m_buffer.mid(4, n), &e);
        m_buffer.remove(0, n + 4);
        if (e.error != QJsonParseError::NoError || !doc.isObject())
            throw std::runtime_error("Invalid JSON frame");
        result.append(doc.object());
    }
    return result;
}
QJsonArray encode(const SkillLoadout &selection) {
    QJsonArray result;
    for (const auto &id : selection)
        result.append(QString::fromStdString(id));
    return result;
}
SkillLoadout loadout(const QJsonValue &value) {
    if (!value.isArray() || value.toArray().size() != int(SkillSlotCount))
        throw std::runtime_error("Invalid skill slots");
    SkillLoadout result;
    const auto entries = value.toArray();
    for (std::size_t i = 0; i < SkillSlotCount; ++i) {
        const auto id = entries[int(i)];
        if (!id.isString() || (!id.toString().isEmpty() && !validSkillId(id.toString().toStdString())))
            throw std::runtime_error("Invalid skill ID");
        result[i] = id.toString().toStdString();
    }
    return result;
}
QJsonArray encode(const SkillCatalog &catalog) {
    QJsonArray result;
    for (const auto &s : catalog)
        result.append(QJsonObject{{"id", QString::fromStdString(s.id)},
                                  {"name", QString::fromStdString(s.name)},
                                  {"description", QString::fromStdString(s.description)},
                                  {"price", s.price},
                                  {"effect", int(s.effect)},
                                  {"cooldown", s.cooldown},
                                  {"speed", s.speed},
                                  {"pitchOffset", s.pitchOffset},
                                  {"fuse", s.fuse},
                                  {"radius", s.radius},
                                  {"duration", s.duration},
                                  {"damage", s.damage},
                                  {"fullDamageRadius", s.fullDamageRadius},
                                  {"throwStyle", int(s.throwStyle)},
                                  {"verticalLift", s.verticalLift},
                                  {"groundRestitution", s.groundRestitution},
                                  {"groundRetention", s.groundRetention}});
    return result;
}
SkillCatalog skills(const QJsonValue &v) {
    if (!v.isArray() || v.toArray().size() > 64)
        throw std::runtime_error("Invalid skill catalog");
    SkillCatalog catalog;
    for (const auto &entry : v.toArray()) {
        const auto s = entry.toObject();
        for (const auto *key : {"id", "name", "description"})
            if (!s[key].isString())
                throw std::runtime_error("Invalid skill text");
        catalog.push_back({s["id"].toString().toStdString(), s["name"].toString().toStdString(),
                           s["description"].toString().toStdString(), integer(s, "price", 0, 1000000),
                           SkillEffect(integer(s, "effect", 0, 3)), number(s, "cooldown", .1, 1000),
                           number(s, "speed", 1, 120), number(s, "pitchOffset", -45, 45),
                           number(s, "fuse", .1, 10), number(s, "radius", .1, 20),
                           number(s, "duration", .1, 60), number(s, "damage", 0, 100),
                           number(s, "fullDamageRadius", 0, 20), ThrowStyle(integer(s, "throwStyle", 0, 1)),
                           number(s, "verticalLift", 0, 60), number(s, "groundRestitution", 0, 1),
                           number(s, "groundRetention", 0, 1)});
    }
    if (!validSkillCatalog(catalog))
        throw std::runtime_error("Invalid skill catalog definitions");
    return catalog;
}
QJsonObject encode(const Command &c) {
    QJsonArray triggers;
    for (bool trigger : c.skills)
        triggers.append(trigger);
    return {{"seq", id(c.seq)},
            {"strafe", c.strafe},
            {"forward", c.forward},
            {"boardId", double(c.boardId)},{"boardKind",c.boardKind},{"yaw", c.yaw},
            {"pitch", c.pitch},
            {"fire", c.fire},
            {"jump", c.jump},
            {"loadJump", c.loadJump},
            {"lean", c.lean},
            {"weapon", int(c.weapon)},
            {"reload", c.reload},
            {"scoped", c.scoped},
            {"skills", triggers},
            {"primaryPressed", c.primaryPressed},
            {"primaryReleased", c.primaryReleased},
            {"cancelSkill", c.cancelSkill},
            {"melee", c.melee}};
}
Command command(const QJsonObject &o) {
    if (!o["fire"].isBool() || !o["jump"].isBool() || !o["reload"].isBool() || !o["scoped"].isBool() ||
        !o["melee"].isBool())
        throw std::runtime_error("Invalid trigger/jump");
    if (!o["primaryPressed"].isBool() || !o["primaryReleased"].isBool() || !o["cancelSkill"].isBool())
        throw std::runtime_error("Invalid throwable action");
    const auto triggers = array(o, "skills", int(SkillSlotCount));
    if (triggers.size() != int(SkillSlotCount))
        throw std::runtime_error("Invalid skill triggers");
    SkillTriggers skillTriggers{};
    for (std::size_t i = 0; i < SkillSlotCount; ++i) {
        if (!triggers[int(i)].isBool())
            throw std::runtime_error("Invalid skill trigger");
        skillTriggers[i] = triggers[int(i)].toBool();
    }
    return {readId(o["seq"]),
            number(o, "strafe", -1, 1),
            number(o, "forward", -1, 1),
            number(o, "yaw", -36000, 36000),
            number(o, "pitch", -85, 85),
            o["fire"].toBool(),
            o["jump"].toBool(),
            number(o, "lean", -1, 1),
            WeaponKind(integer(o, "weapon", 0, int(WeaponCount) - 1)),
            o["reload"].toBool(),
            o["scoped"].toBool(),
            skillTriggers,
            o["primaryPressed"].toBool(),
            o["primaryReleased"].toBool(),
            o["cancelSkill"].toBool(),
            o["melee"].toBool(), o["loadJump"].toBool(false),Id(unsigned(o["boardId"].toInt())),o["boardKind"].toInt()};
}
namespace {
const Map &districtBase() {
    static const Map base = Map::industrialRoad();
    return base;
}
QJsonObject wallObject(const Box &b) {
    return {{"center", vec(b.center)}, {"size", vec(b.size)}};
}
Box parseWall(const QJsonValue &v) {
    const auto b = v.toObject();
    Box box{readVec(b["center"]), readVec(b["size"])};
    if (box.size.x <= 0 || box.size.y <= 0 || box.size.z <= 0)
        throw std::runtime_error("Invalid wall size");
    return box;
}
bool sameVec(Vec3 a, Vec3 b) {
    return a.x == b.x && a.y == b.y && a.z == b.z;
}
bool matchesDistrict(const Map &m) {
    const auto &base = districtBase();
    if (m.walls.size() != base.walls.size() || m.interactiveDoorWall < 0 ||
        m.interactiveDoorWall != base.interactiveDoorWall) return false;
    for (size_t i = 0; i < m.walls.size(); ++i) {
        if (i == size_t(m.interactiveDoorWall)) continue;
        const auto &a = m.walls[i], &b = base.walls[i];
        if (!sameVec(a.center,b.center) || !sameVec(a.size,b.size)) return false;
    }
    return true;
}
} // namespace
QString districtFingerprint() {
    static const QString hash = [] {
        QCryptographicHash h(QCryptographicHash::Sha256);
        for (const auto &b : districtBase().walls)
            h.addData(QJsonDocument(wallObject(b)).toJson(QJsonDocument::Compact));
        return QString::fromLatin1(h.result().toHex());
    }();
    return hash;
}
QJsonObject encode(const Map &m, bool sharedDistrict) {
    if(m.supply) {
        Map base=m;
        base.supply=false;
        base.walls.resize(base.walls.size()-base.spawns.size());
        auto out=encode(base,sharedDistrict);
        out["supply"]=true;
        out["duelSpawn"]=m.duel;
        return out;
    }
    QJsonObject result{{"width", m.width},
            {"depth", m.depth},
            {"underpass", m.underpass},
            {"spawns", list(m.spawns)},
            {"interactiveDoorWall", m.interactiveDoorWall},
            {"doorOpen", m.doorOpen},
            {"randomSpawns", m.randomSpawns},
            {"targets", list(m.targets)}};
    // Static geometry ships on the two hosts. Only the door can change at runtime.
    if (sharedDistrict && matchesDistrict(m)) {
        result["district"] = districtFingerprint();
        result["doorBox"] = wallObject(m.walls[size_t(m.interactiveDoorWall)]);
    } else {
        QJsonArray walls;
        for (const auto &b : m.walls) walls.append(wallObject(b));
        result["walls"] = walls;
    }
    return result;
}
Map map(const QJsonObject &o) {
    Map m;
    m.width = number(o, "width", 10, 1000);
    m.depth = number(o, "depth", 10, 1000);
    m.underpass = o["underpass"].toBool(false);
    if (o.contains("district")) {
        const auto &base = districtBase();
        if (o["district"].toString() != districtFingerprint() || o.contains("walls") ||
            base.interactiveDoorWall < 0 || o["interactiveDoorWall"].toInt(-1) != base.interactiveDoorWall)
            throw std::runtime_error("Incompatible district geometry");
        m.walls = base.walls;
        m.walls.at(size_t(base.interactiveDoorWall)) = parseWall(o["doorBox"]);
    } else {
        // The transport already bounds the JSON frame. Validate every box.
        if (!o["walls"].isArray()) throw std::runtime_error("Missing wall list");
        const auto walls = o["walls"].toArray();
        m.walls.reserve(walls.size());
        for (const auto &v : walls) m.walls.push_back(parseWall(v));
    }
    m.spawns = readList(o["spawns"], 128);
    m.targets = readList(o["targets"], 256);
    m.interactiveDoorWall = o["interactiveDoorWall"].toInt(-1);
    if (m.interactiveDoorWall < -1 || m.interactiveDoorWall >= int(m.walls.size()))
        throw std::runtime_error("Invalid interactive door wall");
    m.doorOpen = o["doorOpen"].toBool(false);
    if (!o["randomSpawns"].isBool())
        throw std::runtime_error("Missing spawn policy");
    m.randomSpawns = o["randomSpawns"].toBool();
    if (m.spawns.empty())
        throw std::runtime_error("Missing spawn points");
    if(o["supply"].toBool()) {
        m.duel=o["duelSpawn"].toBool();
        m.installTables();
    }
    return m;
}
QJsonObject encode(const Snapshot &s) {
    QJsonArray players, targets, traces, bullets, throwables, fields;
    for (const auto &[pid, p] : s.players) {
        QJsonArray magazines;
        QJsonArray owned;
        QJsonObject cooldowns;
        for (const auto &skill : p.ownedSkills)
            owned.append(QString::fromStdString(skill));
        for (const auto &[skill, cooldown] : p.skillCooldowns)
            cooldowns[QString::fromStdString(skill)] = cooldown;
        for (const auto &magazine : p.magazines)
            magazines.append(QJsonObject{{"ammo", magazine.ammo}, {"reload", magazine.reloadRemaining}});
        players.append(QJsonObject{{"id", id(pid)},
                                   {"ack", id(p.ack)},
                                   {"name", QString::fromStdString(p.name)},
                                   {"appearance", QString::fromStdString(p.appearance)},
                                   {"spawnSerial", id(p.spawnSerial)},
                                   {"damageSerial", id(p.damageSerial)},
                                   {"lastDamageTaken", p.lastDamageTaken},
                                   {"position", vec(p.position)},
                                   {"yaw", p.yaw},
                                   {"pitch", p.pitch},
                                   {"verticalVelocity", p.verticalVelocity},
                                   {"grounded", p.grounded},
                                   {"jumpHeld", p.jumpHeld},
                                   {"jumpLoad", p.jumpLoad},
                                   {"lean", p.lean},
                                   {"weapon", int(p.weapon)},
                                   {"magazines", magazines},
                                   {"scoped", p.scoped},
                                   {"primary1",int(p.primary[0])},{"primary2",int(p.primary[1])},
                                   {"melee", p.melee},
                                   {"meleeAttacking", p.meleeAttacking},
                                   {"meleeSerial", id(p.meleeSerial)},
                                   {"meleeStage", p.meleeStage},
                                   {"meleeTime", p.meleeTime},
                                   {"meleeEntryLift", p.meleeEntryLift},
                                   {"lastHitPart", int(p.lastHitPart)},
                                   {"lastDamage", p.lastDamage},
                                   {"headshots", id(p.headshots)},
                                   {"shots", id(p.shots)},
                                   {"hits", id(p.hits)},
                                   {"kills", id(p.kills)},
                                   {"coins", p.coins},
                                   {"skills", encode(p.skills)},
                                   {"ownedSkills", owned},
                                   {"skillCooldowns", cooldowns},
                                   {"variant",p.variant},{"equipAge",p.equipAge},{"pullAge",p.pullAge},{"low",p.low},{"cast",p.cast},{"blind",p.blind},{"throws", id(p.throws)},
                                   {"heldSkill", QString::fromStdString(p.heldSkill)},
                                   {"primed", p.primed},
                                   {"heldFuse", p.heldFuse},
                                   {"suppressFire", p.suppressFire},
                                   {"hp", p.hp},
                                   {"respawn", p.respawn},
                                   {"deaths", id(p.deaths)}});
    }
    for (const auto &t : s.targets)
        targets.append(QJsonObject{
            {"id", id(t.id)}, {"position", vec(t.position)}, {"hp", t.hp}, {"respawn", t.respawn}});
    for (const auto &t : s.traces)
        traces.append(QJsonObject{{"id", id(t.id)},
                                  {"owner", id(t.owner)},
                                  {"from", vec(t.from)},
                                  {"to", vec(t.to)},
                                  {"life", t.life},
                                  {"hit", t.hit},
                                  {"weapon", int(t.weapon)},
                                  {"part", int(t.part)},
                                  {"damage", t.damage}});
    for (const auto &b : s.bullets)
        bullets.append(QJsonObject{{"id", id(b.id)},
                                   {"owner", id(b.owner)},
                                   {"weapon", int(b.weapon)},
                                   {"position", vec(b.position)},
                                   {"ray", vec(b.ray)},
                                   {"remaining", b.remaining}});
    for (const auto &p : s.throwables)
        throwables.append(QJsonObject{{"id", id(p.id)},
                                      {"owner", id(p.owner)},
                                      {"skill", QString::fromStdString(p.skill)},
                                      {"position", vec(p.position)},
                                      {"velocity", vec(p.velocity)},
                                      {"fuse", p.fuse},
                                      {"resting", p.resting}});
    for (const auto &f : s.fields)
        fields.append(QJsonObject{{"id", id(f.id)},
                                  {"owner", id(f.owner)},
                                  {"skill", QString::fromStdString(f.skill)},
                                  {"position", vec(f.position)},
                                  {"radius", f.radius},
                                  {"life", f.life},
                                  {"duration", f.duration},
                                  {"effect", int(f.effect)}});
    QJsonArray fx;
    for(auto &e:s.impacts)fx.append(QJsonObject{{"n",id(e.serial)},{"a",id(e.owner)},{"v",id(e.victim)},{"p",vec(e.point)},{"r",vec(e.ray)},{"h",int(e.part)},{"d",e.damage},{"t",e.dummy},{"k",e.kill}});
    return {{"impacts",fx},{"type", "state"},          {"serial", id(s.serial)},   {"tick", id(s.tick)},
            {"phase", int(s.phase)},    {"remaining", s.remaining}, {"players", players},
            {"targets", targets},       {"traces", traces},         {"bullets", bullets},
            {"throwables", throwables}, {"fields", fields}};
}
Snapshot state(const QJsonObject &o, const Map *arena) {
    Snapshot s;
    if(o.contains("impacts"))for(auto v:array(o,"impacts",64)){
        auto e=v.toObject();
        if(!e["t"].isBool()||!e["k"].isBool())throw std::runtime_error("impact flags");
        s.impacts.push_back({readId(e["n"]),readId(e["a"]),readId(e["v"]),readVec(e["p"]),readVec(e["r"]),HitPart(integer(e,"h",0,int(HitPart::Leg))),number(e,"d",0,10000),e["t"].toBool(),e["k"].toBool()});
    }
    s.serial = readId(o["serial"]);
    s.tick = readId(o["tick"]);
    const auto phase = number(o, "phase", 0, 3);
    if (std::floor(phase) != phase)
        throw std::runtime_error("Invalid phase");
    s.phase = Phase(int(phase));
    s.remaining = number(o, "remaining", 0, 1800);
    for (const auto &v : array(o, "players", int(MaxPlayers))) {
        const auto p = v.toObject();
        Player player;
        player.id = readId(p["id"]);
        player.ack = readId(p["ack"]);
        if (!p["name"].isString() || p["name"].toString().size() > 32)
            throw std::runtime_error("Invalid player name");
        player.name = p["name"].toString().toStdString();
        if (!p["appearance"].isString() || !validAppearanceId(p["appearance"].toString().toStdString()))
            throw std::runtime_error("Invalid character appearance ID");
        player.appearance = p["appearance"].toString().toStdString();
        player.spawnSerial = readId(p["spawnSerial"]);
        player.damageSerial = readId(p["damageSerial"]);
        player.lastDamageTaken = number(p, "lastDamageTaken", 0, 100);
        player.position = readVec(p["position"]);
        player.yaw = number(p, "yaw", -36000, 36000);
        player.pitch = number(p, "pitch", -85, 85);
        player.verticalVelocity = number(p, "verticalVelocity", -100, JumpSpeed + .001);
        if (!p["grounded"].isBool() || !p["jumpHeld"].isBool() || player.position.y < (arena ? arena->terrainBase(player.position) : 0.) - 1e-7)
            throw std::runtime_error("Invalid vertical movement state");
        player.grounded = p["grounded"].toBool();
        player.jumpHeld = p["jumpHeld"].toBool();
        player.jumpLoad = p.contains("jumpLoad") ? number(p, "jumpLoad", 0, JumpLoadDuration + 1e-8) : 0;
        player.lean = number(p, "lean", -1, 1);
        player.weapon = WeaponKind(integer(p, "weapon", 0, int(WeaponCount) - 1));
        const auto magazines = array(p, "magazines", int(WeaponCount));
        if (magazines.size() != int(WeaponCount) || !p["scoped"].isBool())
            throw std::runtime_error("Invalid loadout");
        for (int i = 0; i < magazines.size(); ++i) {
            const auto magazine = magazines[i].toObject();
            player.magazines[std::size_t(i)] = {
                integer(magazine, "ammo", 0, weaponSpecs()[std::size_t(i)].capacity),
                number(magazine, "reload", 0, weaponSpecs()[std::size_t(i)].reloadSeconds + 1e-7)};
        }
        player.scoped = p["scoped"].toBool();
        if (!p["melee"].isBool() || !p["meleeAttacking"].isBool())
            throw std::runtime_error("Invalid melee equipment/action state");
        if(p.contains("primary1")) {
            auto &a=player.primary;
            a={WeaponKind(integer(p,"primary1",0,int(WeaponKind::Count))),
               WeaponKind(integer(p,"primary2",0,int(WeaponKind::Count)))};
            if(a[0]==WeaponKind::Pistol || a[1]==WeaponKind::Pistol ||
               (a[1]!=WeaponKind::Count && (a[0]==a[1] || a[0]==WeaponKind::Count)))
                throw std::runtime_error("Invalid primary slots");
        }
        player.melee = p["melee"].toBool();
        player.meleeAttacking = p["meleeAttacking"].toBool();
        player.meleeSerial = readId(p["meleeSerial"]);
        player.meleeStage = integer(p, "meleeStage", 0, int(meleeSpec().stages.size()) - 1);
        // Active attacks retain the combat clock's original strict boundary.
        // Protocol 14 carries a short, non-damaging second-cut hold/return and
        // its entry contribution for a confirmed first/third-cut transition.
        const double meleeTimeLimit = player.meleeAttacking ? meleeDuration(player.meleeStage)
                                                           : meleePresentationDuration(player.meleeStage);
        player.meleeTime = number(p, "meleeTime", 0, meleeTimeLimit + 1e-7);
        player.meleeEntryLift = number(p, "meleeEntryLift", 0, 1);
        if ((player.melee && player.scoped) ||
            (player.meleeAttacking && (!player.melee || player.meleeSerial == 0)) ||
            (player.meleeTime > meleeDuration(player.meleeStage) + 1e-7 && player.meleeSerial == 0) ||
            (player.meleeEntryLift > 0 &&
             (!player.melee || player.meleeStage == 1 || player.meleeSerial == 0)) ||
            (!player.melee && (player.meleeAttacking || player.meleeTime != 0 || player.meleeStage != 0)))
            throw std::runtime_error("Inconsistent melee animation state");
        player.lastHitPart = HitPart(integer(p, "lastHitPart", 0, int(HitPart::Leg)));
        player.lastDamage = number(p, "lastDamage", 0, 10000);
        player.headshots = readId(p["headshots"]);
        player.shots = readId(p["shots"]);
        player.hits = readId(p["hits"]);
        player.kills = readId(p["kills"]);
        if (!p["heldSkill"].isString() || !p["primed"].isBool() || !p["suppressFire"].isBool())
            throw std::runtime_error("Invalid held skill");
        player.heldSkill = p["heldSkill"].toString().toStdString();
        player.primed = p["primed"].toBool();
        player.suppressFire = p["suppressFire"].toBool();
        player.heldFuse = number(p, "heldFuse", 0, 10);
        player.hp = number(p, "hp", 0, 100);
        player.respawn = number(p, "respawn", 0, 3);
        player.deaths = readId(p["deaths"]);
        if ((!player.heldSkill.empty() && !validSkillId(player.heldSkill)) ||
            (player.primed && (player.heldSkill.empty() || player.heldFuse <= 0 || player.hp <= 0)) ||
            (!player.primed && player.heldFuse != 0) || (player.hp > 0 && player.respawn != 0))
            throw std::runtime_error("Invalid held fuse / life state");
        if ((player.melee && (!player.heldSkill.empty() || player.primed || player.hp <= 0)) ||
            (player.meleeAttacking && s.phase != Phase::Running))
            throw std::runtime_error("Melee action conflicts with skill/life/round state");
        player.coins = integer(p, "coins", 0, 1000000);
        player.skills = loadout(p["skills"]);
        for (const auto &owned : array(p, "ownedSkills", 64)) {
            if (!owned.isString() || !validSkillId(owned.toString().toStdString()) ||
                !player.ownedSkills.insert(owned.toString().toStdString()).second)
                throw std::runtime_error("Invalid owned skill");
        }
        if (!p["skillCooldowns"].isObject() || p["skillCooldowns"].toObject().size() > 64)
            throw std::runtime_error("Invalid skill cooldowns");
        const auto cooldowns = p["skillCooldowns"].toObject();
        for (auto it = cooldowns.begin(); it != cooldowns.end(); ++it) {
            if (!validSkillId(it.key().toStdString()))
                throw std::runtime_error("Invalid cooldown ID");
            const auto key = it.key().toUtf8();
            player.skillCooldowns[it.key().toStdString()] = number(cooldowns, key.constData(), 0, 1000);
        }
        player.variant=integer(p,"variant",0,4);player.low=p["low"].toBool();
        player.equipAge=number(p,"equipAge",0,1);player.pullAge=number(p,"pullAge",0,1);player.cast=number(p,"cast",0,2);player.blind=number(p,"blind",0,4);player.throws = readId(p["throws"]);
        if (!player.id || !s.players.emplace(player.id, player).second)
            throw std::runtime_error("Duplicate player ID");
    }
    std::map<Id, bool> targetIds;
    for (const auto &v : array(o, "targets", 256)) {
        const auto t = v.toObject();
        Target target{readId(t["id"]), readVec(t["position"]), number(t, "hp", 0, 100),
                      number(t, "respawn", 0, 3)};
        if (!target.id || !targetIds.emplace(target.id, true).second)
            throw std::runtime_error("Duplicate target ID");
        s.targets.push_back(target);
    }
    for (const auto &v : array(o, "traces", 256)) {
        const auto t = v.toObject();
        if (!t["hit"].isBool())
            throw std::runtime_error("Invalid hit flag");
        s.traces.push_back({readId(t["id"]), readId(t["owner"]), readVec(t["from"]), readVec(t["to"]),
                            number(t, "life", 0, 0.2), t["hit"].toBool(),
                            WeaponKind(integer(t, "weapon", 0, int(WeaponCount) - 1)),
                            HitPart(integer(t, "part", 0, int(HitPart::Leg))),
                            number(t, "damage", 0, 10000)});
    }
    for (const auto &v : array(o, "bullets", 256)) {
        const auto b = v.toObject();
        Bullet bullet{readId(b["id"]),
                      readId(b["owner"]),
                      WeaponKind(integer(b, "weapon", 0, int(WeaponCount) - 1)),
                      readVec(b["position"]),
                      readVec(b["ray"]),
                      number(b, "remaining", 0, 120)};
        if (!bullet.id || !bullet.owner || std::abs(bullet.ray.length() - 1) > 1e-5)
            throw std::runtime_error("Invalid projectile");
        s.bullets.push_back(bullet);
    }
    for (const auto &v : array(o, "throwables", 64)) {
        const auto p = v.toObject();
        if (!p["skill"].isString() || !validSkillId(p["skill"].toString().toStdString()) ||
            !p["resting"].isBool())
            throw std::runtime_error("Invalid throwable");
        Throwable t{readId(p["id"]),        readId(p["owner"]),     p["skill"].toString().toStdString(),
                    readVec(p["position"]), readVec(p["velocity"]), number(p, "fuse", 0, 10),
                    p["resting"].toBool()};
        if (!t.id || !t.owner || t.velocity.length() > 2000)
            throw std::runtime_error("Invalid throwable state");
        s.throwables.push_back(t);
    }
    for (const auto &v : array(o, "fields", 32)) {
        const auto f = v.toObject();
        if (!f["skill"].isString() || !validSkillId(f["skill"].toString().toStdString()))
            throw std::runtime_error("Invalid field skill");
        SkillField field{readId(f["id"]),
                         readId(f["owner"]),
                         f["skill"].toString().toStdString(),
                         readVec(f["position"]),
                         number(f, "radius", .1, 20),
                         number(f, "life", 0, 60),
                         number(f, "duration", .1, 60),
                         SkillEffect(integer(f, "effect", 0, 3))};
        if (!field.id || !field.owner || field.life > field.duration)
            throw std::runtime_error("Invalid skill field");
        s.fields.push_back(field);
    }
    return s;
}
} // namespace fps::wire
