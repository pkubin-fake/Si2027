#pragma once
#include "world.h"
#include <deque>

namespace fps::visual {
// Keep the replication lifetime independent of the shorter visual travel.
constexpr double FlightSeconds = .090;
inline double traceProgress(const Trace &trace) {
    return (TraceRetentionSeconds-trace.life)/FlightSeconds;
}
struct ShotEffect {
    Id serial;
    int hand;
    double start;
    double progress(double now) const {
        return std::clamp((now-start)/FlightSeconds,0.,1.);
    }
};
class ShotEffects {
    Id owner=0, spawn=0, seen=0;
    int nextHand=0;
    std::deque<ShotEffect> active;
public:
    const std::deque<ShotEffect> &events() const {return active;}
    void update(const Player *p, double now) {
        if(!p || p->hp<=0) {
            active.clear();
            owner=0;
            return;
        }
        // A join, respawn or round reset is a new baseline. Never replay the
        // scoreboard when returning to a player with a nonzero shot count.
        if(owner!=p->id || spawn!=p->spawnSerial || p->shots<seen) {
            owner=p->id;
            spawn=p->spawnSerial;
            seen=p->shots;
            active.clear();
            nextHand=0;
        }
        while(!active.empty() && active.front().progress(now)>=1.)active.pop_front();
        // Consume successful shots, not input events, trace segments or hits.
        // Spread batched updates slightly so their two positions do not coincide.
        if(p->shots-seen>64)seen=p->shots-64;
        while(seen<p->shots) {
            const double start=active.empty()?now:std::max(now,active.back().start+.032);
            const bool paired=p->weapon==WeaponKind::Smg;
            active.push_back({++seen,paired?nextHand:0,start});
            if(paired)nextHand^=1;
        }
    }
};
}
