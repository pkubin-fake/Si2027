#include "skills.h"
#include <algorithm>
#include <cmath>
#include <set>

namespace fps {
const SkillCatalog &defaultSkills() {
    static const SkillCatalog catalog{{"smoke", "烟雾弹", "落地展开白色半球烟幕，遮挡视线但不挡子弹。", 0,
                                       SkillEffect::Smoke, 10, 13, 0, 6, 4, 8, 0, .65,
                                       ThrowStyle::ShortLob, 3, .35, .35},
                                      {"frag","手雷","松手投出，延时爆炸",0,SkillEffect::Explosion,6,13,0,1.45,6,.65,100,.65,ThrowStyle::ShortLob,3,.24,.32},
 {"fire","燃烧瓶","落地燃烧五秒",0,SkillEffect::Fire,10,13,0,6,3.2,5,6,.65,ThrowStyle::ShortLob,3,0,0},
 {"flash","闪光弹","近处直视时致盲",0,SkillEffect::Flash,8,13,0,1.8,16,.44,0,.65,ThrowStyle::ShortLob,3,.29,.32}};
    return catalog;
}
const SkillSpec *findSkill(const SkillCatalog &catalog, const std::string &id) {
    const auto it = std::find_if(catalog.begin(), catalog.end(), [&](const auto &s) { return s.id == id; });
    return it == catalog.end() ? nullptr : &*it;
}
bool validSkillId(const std::string &id) {
    return !id.empty() && id.size() <= 32 && std::all_of(id.begin(), id.end(), [](unsigned char c) {
        return (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '_';
    });
}
bool validSkillCatalog(const SkillCatalog &catalog) {
    if (catalog.empty() || catalog.size() > 64)
        return false;
    std::set<std::string> ids;
    for (const auto &s : catalog) {
        if (!validSkillId(s.id) || !ids.insert(s.id).second || s.name.empty() || s.name.size() > 128 ||
            s.description.size() > 1024 || s.price < 0 || s.price > 1000000 ||
            (s.effect != SkillEffect::Smoke && s.effect != SkillEffect::Explosion && s.effect!=SkillEffect::Flash && s.effect!=SkillEffect::Fire) ||
            (s.throwStyle != ThrowStyle::FixedSpeed && s.throwStyle != ThrowStyle::ShortLob))
            return false;
        for (double n : {s.cooldown, s.speed, s.fuse, s.radius, s.duration, s.damage, s.fullDamageRadius,
                         s.verticalLift, s.groundRestitution, s.groundRetention})
            if (!std::isfinite(n) || n < 0 || n > 1000)
                return false;
        if (!std::isfinite(s.pitchOffset) || s.pitchOffset < -45 || s.pitchOffset > 45 || s.cooldown < .1 ||
            s.speed < 1 || s.speed > 120 || s.fuse < .1 || s.fuse > 10 || s.radius < .1 || s.radius > 20 ||
            s.duration < .1 || s.duration > 60 || s.fullDamageRadius >= s.radius || s.damage > 100 ||
            s.verticalLift > 60 || s.groundRestitution > 1 || s.groundRetention > 1)
            return false;
    }
    return true;
}
double explosionDamage(const SkillSpec &s, double distance) {
    if (!std::isfinite(distance) || distance < 0 || distance >= s.radius)
        return 0;
    if (distance <= s.fullDamageRadius)
        return s.damage;
    return s.damage * (s.radius - distance) / (s.radius - s.fullDamageRadius);
}
} // namespace fps
