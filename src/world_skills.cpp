#include "throwphysics.h"
#include "world.h"

namespace fps {
namespace {
Vec3 closest(Vec3 p, const Box &b) {
    return {std::clamp(p.x, b.center.x - b.size.x / 2, b.center.x + b.size.x / 2),
            std::clamp(p.y, b.center.y - b.size.y / 2, b.center.y + b.size.y / 2),
            std::clamp(p.z, b.center.z - b.size.z / 2, b.center.z + b.size.z / 2)};
}
} // namespace
double fieldRadius(const SkillField &f) {
    return f.effect == SkillEffect::Smoke
               ? f.radius * std::clamp((f.duration - f.life) / .4, .01, 1.) * std::clamp(f.life, 0., 1.)
               : f.radius * std::clamp((f.duration - f.life) / f.duration, .05, 1.);
}
bool smokeOccludes(const std::vector<SkillField> &fields, Vec3 from, Vec3 to) {
    for (const auto &f : fields) {
        if (f.effect != SkillEffect::Smoke || f.life <= 0)
            continue;
        const Vec3 delta = to - from, rel = from - f.position;
        const double radius = fieldRadius(f), a = dot(delta, delta), b = dot(rel, delta);
        if (a < 1e-12)
            continue;
        const double disc = b * b - a * (dot(rel, rel) - radius * radius);
        if (disc < 0)
            continue;
        double lo = std::max(0., (-b - std::sqrt(disc)) / a);
        double hi = std::min(1., (-b + std::sqrt(disc)) / a);
        if (delta.y > 1e-9)
            lo = std::max(lo, (f.position.y - from.y) / delta.y);
        else if (delta.y < -1e-9)
            hi = std::min(hi, (f.position.y - from.y) / delta.y);
        else if (from.y < f.position.y)
            continue;
        if (hi - lo > 1e-5)
            return true;
    }
    return false;
}
bool World::configureSkills(Id id, const SkillLoadout &loadout, std::string &message) {
    const auto it = m_state.players.find(id);
    if (it == m_state.players.end()) {
        message = "玩家未连接。";
        return false;
    }
    auto &p = it->second;
    if((loadout[0]!="smoke"&&loadout[0]!="flash")||(loadout[1]!="fire"&&loadout[1]!="frag")){
        message="每组限选一种";return false;
    }
    if(p.primed || p.cast>0 || !p.heldSkill.empty()){
        message="请先完成投掷或收起道具";return false;
    }
    std::set<std::string> purchases;
    int cost = 0;
    for (const auto &id : loadout) {
        if (id.empty())
            continue;
        const auto *s = findSkill(m_skills, id);
        if (!s) {
            message = "服务器没有该技能；配置未改变。";
            return false;
        }
        if (!p.ownedSkills.count(id) && purchases.insert(id).second)
            cost += s->price;
    }
    if (cost > p.coins) {
        message = "金币不足；配置未改变。";
        return false;
    }
    p.coins -= cost;
    p.ownedSkills.insert(purchases.begin(), purchases.end());
    // A change of equipment cannot reset the slot cooldown.
    for(size_t i=0;i<loadout.size();++i)if(!p.skills[i].empty() && p.skills[i]!=loadout[i]){
        const double left=p.skillCooldowns[p.skills[i]];
        if(left>0)p.skillCooldowns[loadout[i]]=std::max(left,p.skillCooldowns[loadout[i]]);
    }
    p.skills = loadout;
    p.heldSkill.clear();
    p.heldFuse = 0;
    message = "已更新投掷物";
    return true;
}
void World::updateSkills(Player &p, const Command &cmd) {
    for (auto &[id, cd] : p.skillCooldowns) {
        (void)id;
        cd = std::max(0., cd - Step);
    }
    if (cmd.primaryReleased || (cmd.primaryPressed && p.heldSkill.empty()))
        p.suppressFire = false;
    p.blind=std::max(0.,p.blind-Step);
    if(p.cast>0){
        p.equipAge=std::min(1.,p.equipAge+Step);
        p.pullAge=std::min(1.,p.pullAge+Step);
        const double last=p.cast;p.cast=std::max(0.,last-Step);
        if(last>p.finish()&&p.cast<=p.finish())launchHeld(p);
        p.suppressFire=true;
        return;
    }
    if(cmd.cancelSkill){
        const double flash=p.blind;dropHeld(p);p.blind=flash;p.suppressFire=true;return;
    }
    for (std::size_t slot = 0; slot < SkillSlotCount && !p.primed; ++slot) {
        const auto *s = findSkill(m_skills, p.skills[slot]);
        if (!cmd.skills[slot] || !s || p.skillCooldowns[s->id] > 1e-8)
            continue;
        p.heldSkill = p.heldSkill == s->id ? std::string{} : s->id;
        p.variant=s->id=="frag"?1:s->id=="fire"?2:s->id=="smoke"?3:4;
        p.equipAge=p.pullAge=0;
        cancelMelee(p);
        p.melee = false;
        p.heldFuse = 0;
        p.magazines[std::size_t(p.weapon)].reloadRemaining = 0;
        p.suppressFire = true;
        p.scoped = false;
        break;
    }
    const auto *s = findSkill(m_skills, p.heldSkill);
    if (!s)
        return;
    p.low=cmd.scoped;
    p.equipAge=std::min(1.,p.equipAge+Step);
    if(p.primed)p.pullAge=std::min(1.,p.pullAge+Step);
    const auto active =
        m_state.throwables.size() + std::count_if(m_state.players.begin(), m_state.players.end(),
                                                  [](const auto &pair) { return pair.second.primed; });
    if (cmd.primaryPressed && !p.primed && active < 64) {
        p.primed=true;
        p.heldFuse=s->fuse;
    }
    if(cmd.primaryReleased&&p.primed){
        const double prep=std::max({0.,.32-p.equipAge,(p.low?.12:.21)-p.pullAge});
        p.cast=prep+p.windup()+p.finish();
    }
}
bool World::launchHeld(Player &p) {
    const auto *s = findSkill(m_skills, p.heldSkill);
    if (!s || m_state.throwables.size() >= 64)
        return false;
    const auto plan = planThrow(m_map, m_state, p, *s);
    m_state.throwables.push_back(
        {m_nextThrowable++, p.id, s->id, plan.origin, plan.velocity, p.primed ? p.heldFuse : s->fuse, false});
    p.skillCooldowns[s->id] = s->cooldown;
    ++p.throws;
    p.heldSkill.clear();
    p.heldFuse = 0;
    p.primed = p.scoped = false;
    p.suppressFire = true;
    return true;
}
void World::dropHeld(Player &p) {
    p.cast=p.blind=0;
    p.heldSkill.clear();
    p.heldFuse = 0;
    p.primed = false;
}
void World::damagePlayer(Player &p, double damage, Id owner, HitPart part) {
    if (p.hp <= 0 || damage <= 0)
        return;
    const double before = p.hp;
    p.hp = std::max(0., part==HitPart::None ? p.hp-damage : std::round((p.hp-damage)*1e6)/1e6);
    ++p.damageSerial;
    p.lastDamageTaken = before - p.hp;
    if(part==HitPart::None){
        auto a=m_state.players.find(owner);
        if(a!=m_state.players.end()&&owner!=p.id)
            impact(owner,p.id,false,p.position+Vec3{0,1.24,0},unit(p.position-a->second.position),part,damage,p.hp);
    }
    if (auto shooter = m_state.players.find(owner); shooter != m_state.players.end() && owner != p.id) {
        ++shooter->second.hits;
        shooter->second.lastHitPart = part;
        shooter->second.lastDamage = damage;
        if (part == HitPart::Head)
            ++shooter->second.headshots;
        if (p.hp <= 0)
            ++shooter->second.kills;
    }
    if (p.hp <= 0) {
        dropHeld(p);
        ++p.deaths;
        p.respawn = 3;
        p.lean = p.verticalVelocity = 0;
        p.jumpHeld = p.scoped = false;
        p.jumpLoad = 0;
        cancelMelee(p);
        p.melee = false;
        p.suppressFire = true;
    }
}
void World::detonate(const Throwable &projectile, const SkillSpec &s) {
    if (m_state.fields.size() >= 32)
        m_state.fields.erase(m_state.fields.begin());
    Vec3 center = projectile.position;
    if(s.effect==SkillEffect::Smoke||s.effect==SkillEffect::Fire)center.y=std::max(0.,center.y-ThrowableRadius+.02);
    m_state.fields.push_back({m_nextField++, projectile.owner, s.id, center, s.radius, s.duration, s.duration, s.effect});
    if(s.effect==SkillEffect::Flash){
        for(auto &[id,p]:m_state.players){
            auto eye=eyePosition(m_map,p),v=center-eye;double d=v.length();
            if(d>=s.radius||p.hp<=0)continue;
            bool blocked=smokeOccludes(m_state.fields,eye,center);
            for(auto &w:m_map.walls)if(auto hit=rayBox(eye,unit(v),w,d);hit&&*hit<d-.02){blocked=true;break;}
            double facing=dot(unit(v),direction(p.yaw,p.pitch));
            if(!blocked)p.blind=std::max(p.blind,(.22+2.65*std::clamp(facing+.1,0.,1.))*(1-d/s.radius));
        }
    }
    if(s.effect!=SkillEffect::Explosion)return;
    pulse(projectile,s);
}
void World::pulse(const Throwable &projectile,const SkillSpec &s){
    auto center=projectile.position;
    auto blastDamage = [&](const std::vector<Hitbox> &boxes) {
        double distance = s.radius;
        for (const auto &box : boxes) {
            const Vec3 delta = closest(center, box.box) - center;
            const double d = delta.length();
            bool blocked = false;
            for (const auto &wall : m_map.walls)
                if (auto hit = rayBox(center, unit(delta), wall, d); hit && *hit < d - .002) {
                    blocked = true;
                    break;
                }
            if (!blocked)
                distance = std::min(distance, std::max(0., d - ThrowableRadius));
        }
        return explosionDamage(s, distance);
    };
    for (auto &t : m_state.targets) {
        if (t.hp <= 0)
            continue;
        const double damage = blastDamage(targetHitboxes(t.position));
        if (damage <= 0)
            continue;
        t.hp = std::max(0., t.hp - damage);
        impact(projectile.owner,t.id,true,t.position+Vec3{0,1.24,0},unit(t.position-projectile.position),HitPart::None,damage,t.hp);
        if (t.hp <= 0)
            t.respawn = 3;
        if (auto owner = m_state.players.find(projectile.owner); owner != m_state.players.end()) {
            auto &p = owner->second;
            ++p.hits;
            p.lastHitPart = HitPart::None;
            p.lastDamage = damage;
            if (t.hp <= 0)
                ++p.kills;
        }
    }
    for (auto &[id, p] : m_state.players) {
        (void)id;
        damagePlayer(p, blastDamage(playerHitboxes(p)), projectile.owner);
    }
}
void World::advanceSkills() {
    for (auto &f : m_state.fields)
    {
        int prev=int(std::round((f.duration-f.life)/Step));
        f.life-=Step;
        if(f.effect==SkillEffect::Fire && prev%15==0)
            if(auto spec=findSkill(m_skills,f.skill))pulse({f.id,f.owner,f.skill,f.position,{},0,true},*spec);
    }
    m_state.fields.erase(std::remove_if(m_state.fields.begin(), m_state.fields.end(),
                                        [](const auto &f) { return f.life <= 1e-8; }),
                         m_state.fields.end());
    auto pending = std::move(m_state.throwables);
    m_state.throwables.clear();
    const auto shapes = detail::throwColliders(m_map, m_state);
    for (auto p : pending) {
        const auto *s = findSkill(m_skills, p.skill);
        if (!s)
            continue;
        p.fuse = std::max(0., p.fuse - Step);
        const bool landed = detail::advanceThrowable(p, *s, shapes);
        if (detail::throwableOutOfBounds(m_map, p) ||
            (s->effect == SkillEffect::Smoke && p.fuse <= 1e-8 && !landed))
            continue; // Safety removal is not an explosion, and matches preview termination.
        if (p.fuse <= 1e-8 || ((s->effect == SkillEffect::Smoke||s->effect==SkillEffect::Fire) && landed))
            detonate(p, *s);
        else
            m_state.throwables.push_back(p);
    }
}
} // namespace fps
