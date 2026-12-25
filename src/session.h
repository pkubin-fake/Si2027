#pragma once
#include "wire.h"
#include <QElapsedTimer>
#include <QJsonArray>
#include <QObject>
#include <QTcpSocket>
#include <deque>

namespace fps {
class Session final : public QObject {
  public:
    Session();
    ~Session() override;
    void connectTo(const QString &host, quint16 port, const QString &name);
    void disconnect();
    void stop();
    void request(const QString &command);
    void setPresence(bool ready,bool selected,bool attached);
    // One-based terminal slot. Unknown, detached, choosing, confirmed.
    int duelStatus(int slot) const {
        if(!m_online || !m_haveState || slot<1 || slot>2 || m_duelStatus.size()!=2)
            return -1;
        return m_duelStatus.at(slot-1).toInt(-1);
    }
    qint64 duelIntroAt = -1;
    void interact();
    void configureSkills(const SkillLoadout &);
    void setAppearance(const QString &assetId);
    const SkillCatalog &skills() const { return m_skills; }
    QString loadoutStatus() const { return m_loadoutStatus; }
    void advance(double seconds, const Command &input);
    const Snapshot &view() const { return m_view; }
    const Map &map() const { return m_map; }
    Id playerId() const { return m_id; }
    bool online() const { return m_online; }
    bool haveState() const { return m_haveState; }
    QString status() const { return m_status; }
    QString endpoint() const { return m_host + ':' + QString::number(m_port); }
    QString host() const { return m_host; }
    quint16 port() const { return m_port; }
    double rtt() const { return m_rtt; }
    double duration() const { return m_duration; }
    std::size_t capacity() const { return m_capacity; }
    std::size_t pendingCount() const { return m_pending.size(); }
    std::uint64_t mapRevision() const { return m_mapRevision; }
    const Player *local() const;

  private:
    void send(const QJsonObject &o);
    void receive();
    void handle(const QJsonObject &o);
    void fail(const QString &message);
    void apply(Snapshot state);
    void present();
    QTcpSocket m_socket;
    wire::Decoder m_decoder;
    QElapsedTimer m_clock;
    Map m_map = Map::industrialOutpost();
    Snapshot m_latest, m_previous, m_view;
    QString m_host, m_name, m_status = QStringLiteral("未连接；点击右上角连接服务器。");
    quint16 m_port = 45455;
    Id m_id = 0, m_sequence = 0;
    bool m_online = false, m_haveState = false, m_failed = false;
    qint64 m_lastReceive = 0, m_lastPing = 0;
    double m_rtt = -1, m_duration = 180;
    std::size_t m_capacity = MaxPlayers;
    double m_stepAccumulator = 0, m_sendAccumulator = 0, m_sinceState = 0;
    Player m_prediction;
    Vec3 m_correction;
    double m_leanCorrection = 0;
    bool m_jumpQueued = false;
    bool m_reloadQueued = false;
    SkillTriggers m_skillsQueued{};
    bool m_primaryPressedQueued = false, m_primaryReleasedQueued = false, m_cancelSkillQueued = false;
    SkillCatalog m_skills = defaultSkills();
    QString m_loadoutStatus;
    QString m_appearance;
    Command m_latestInput;
    std::deque<Command> m_pending;
    QJsonArray m_unsent, m_duelStatus;
    std::uint64_t m_mapRevision = 0;
};
} // namespace fps
