#pragma once
#include "world.h"

namespace fps {
// Server event counter, not predicted health: multiple hits between snapshots still trigger feedback.
class DamageFeedback {
  public:
    void update(const Player *player, Phase phase, bool online, double seconds) {
        m_remaining = std::max(0., m_remaining - std::max(0., seconds));
        if (!online || !player || phase != Phase::Running) {
            reset();
            return;
        }
        if (!m_known || m_player != player->id || m_spawn != player->spawnSerial) {
            reset();
            m_known = true;
            m_player = player->id;
            m_spawn = player->spawnSerial;
            m_damage = player->damageSerial;
            return;
        }
        if (player->damageSerial > m_damage && player->lastDamageTaken > 0) {
            m_remaining = Duration;
            m_peak = .65 + .35 * std::clamp(player->lastDamageTaken / 100, 0., 1.);
        }
        m_damage = player->damageSerial;
    }
    double strength() const { return m_peak * m_remaining / Duration; }
    void reset() {
        m_remaining = m_peak = 0;
        m_known = false;
    }
    static constexpr double Duration = .45;

  private:
    bool m_known = false;
    Id m_player = 0, m_spawn = 0, m_damage = 0;
    double m_remaining = 0, m_peak = 0;
};
} // namespace fps
