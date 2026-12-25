#include "session.h"
#include <stdexcept>

namespace fps {
Session::Session() {
    m_clock.start();
    connect(&m_socket, &QTcpSocket::connected, this, [this] {
        m_socket.setSocketOption(QAbstractSocket::LowDelayOption, 1);
        m_status = QStringLiteral("已连接，正在验证 3D 协议…");
        send({{"type", "hello"}, {"game", wire::Game}, {"version", wire::Version}, {"name", m_name}, {"district",wire::districtFingerprint()}, {"slot",qEnvironmentVariableIntValue("FPS_DUEL_SLOT")}});
    });
    connect(&m_socket, &QTcpSocket::readyRead, this, [this] { receive(); });
    connect(&m_socket, &QTcpSocket::disconnected, this, [this] {
        m_online = false;
        stop();
        if (!m_failed)
            m_status = QStringLiteral("连接已断开；点击连接服务器重试。");
    });
    connect(&m_socket, &QTcpSocket::errorOccurred, this, [this](QAbstractSocket::SocketError error) {
        // Windows can report FIN in the same turn as the last rejection frame.
        // Decode it first and preserve the server's reason instead of replacing
        // "room full / incompatible version" with a generic closed-connection error.
        if (!m_failed && error == QAbstractSocket::RemoteHostClosedError && m_socket.bytesAvailable())
            receive();
        if (!m_failed)
            fail(m_socket.errorString());
    });
}
Session::~Session() {
    QObject::disconnect(&m_socket, nullptr, this, nullptr);
    m_socket.abort();
}
void Session::connectTo(const QString &host, quint16 port, const QString &name) {
    m_socket.abort();
    m_decoder = {};
    m_latest = {};
    m_previous = {};
    m_view = {};
    m_id = m_sequence = 0;
    m_online = m_haveState = m_failed = false;
    duelIntroAt=-1;
    m_duelStatus={};
    m_pending.clear();
    m_unsent = {};
    m_stepAccumulator = m_sendAccumulator = m_sinceState = 0;
    m_correction = {};
    m_leanCorrection = 0;
    m_latestInput = {};
    m_jumpQueued = false;
    m_reloadQueued = false;
    m_skillsQueued = {};
    m_primaryPressedQueued = m_primaryReleasedQueued = m_cancelSkillQueued = false;
    m_skills = defaultSkills();
    m_loadoutStatus.clear();
    m_clock.restart();
    m_lastReceive = 0;
    m_lastPing = -1000;
    m_rtt = -1;
    m_duration = 180;
    m_capacity = MaxPlayers;
    m_host = host.trimmed();
    m_port = port;
    m_name = name.trimmed();
    m_status = QStringLiteral("正在连接 %1…").arg(endpoint());
    m_socket.setReadBufferSize(wire::MaxFrame * 2 + 8);
    m_socket.connectToHost(m_host, m_port);
}
void Session::disconnect() {
    stop();
    m_socket.abort();
    m_online = false;
    m_status = QStringLiteral("已断开连接。");
}
const Player *Session::local() const {
    auto p = m_view.players.find(m_id);
    return p == m_view.players.end() ? nullptr : &p->second;
}
void Session::send(const QJsonObject &o) {
    if (m_socket.state() != QAbstractSocket::ConnectedState)
        return;
    if (m_socket.bytesToWrite() > wire::MaxPending) {
        fail(QStringLiteral("发送积压，请重新连接。"));
        return;
    }
    m_socket.write(wire::frame(o));
}
void Session::fail(const QString &message) {
    if(qEnvironmentVariableIntValue("FPS_REMOTE_RENDER_TEST")!=0 || qEnvironmentVariableIntValue("FPS_REMOTE_RENDER")!=0)
        qWarning().noquote()<<"REMOTE_SESSION_ERROR"<<message;
    m_failed = true;
    m_online = false;
    stop();
    m_status = message;
    m_socket.abort();
}
void Session::receive() {
    try {
        const auto messages = m_decoder.feed(m_socket.readAll());
        m_lastReceive = m_clock.elapsed();
        for (const auto &o : messages) {
            handle(o);
            if (m_failed)
                break;
        }
    } catch (const std::exception &e) {
        fail(QString::fromUtf8(e.what()));
    }
}
void Session::handle(const QJsonObject &o) {
    const auto type = o["type"].toString();
    if (type == "error") {
        fail(o["message"].toString());
        return;
    }
    if (type == "notice") {
        m_status = o["message"].toString();
        return;
    }
    if (type == "loadout_result" && m_online) {
        if (!o["ok"].isBool() || !o["message"].isString())
            throw std::runtime_error("Invalid loadout response");
        m_loadoutStatus = o["message"].toString().left(256);
        return;
    }
    if (type == "welcome") {
        if (o["game"].toString() != wire::Game || o["version"].toInt(-1) != wire::Version)
            throw std::runtime_error("3D 协议不兼容。");
        m_id = wire::readId(o["id"]);
        if (!m_id)
            throw std::runtime_error("Invalid local player ID");
        m_map = wire::map(o["map"].toObject());
        if(qEnvironmentVariableIntValue("FPS_REMOTE_RENDER_TEST")!=0)
            qInfo()<<"REMOTE_SESSION_WELCOME"<<m_map.walls.size();
        m_skills = wire::skills(o["skills"]);
        ++m_mapRevision;
        m_duration = wire::number(o, "duration", 60, 1800);
        const auto capacity = wire::number(o, "capacity", 1, double(MaxPlayers));
        if (capacity != std::floor(capacity))
            throw std::runtime_error("Invalid room capacity");
        m_capacity = std::size_t(capacity);
        m_online = true;
        setAppearance(m_appearance);
        m_status = QStringLiteral("已连接 %1 · 全状态练习模式（无 DMA）").arg(endpoint());
    } else if (type == "state" && m_online) {
        duelIntroAt=qint64(o["introAt"].toDouble(-1));
        m_duelStatus=o["duelStatus"].toArray();
        apply(wire::state(o, &m_map));
    }
    else if (type == "map" && m_online) {
        m_map = wire::map(o["map"].toObject());
        ++m_mapRevision;
    }
    else if (type == "config" && m_online)
        m_duration = wire::number(o, "duration", 60, 1800);
    else if (type == "pong") {
        const auto stamp = wire::readId(o["stamp"]);
        if (stamp <= Id(m_clock.elapsed()))
            m_rtt = double(Id(m_clock.elapsed()) - stamp);
    } else
        throw std::runtime_error("Unexpected server message");
}
void Session::stop() {
    m_latestInput.strafe = m_latestInput.forward = 0;
    m_latestInput.fire = false;
    m_latestInput.jump = false;
    m_latestInput.lean = 0;
    m_latestInput.reload = m_latestInput.scoped = false;
    m_latestInput.skills = {};
    m_latestInput.primaryPressed = m_latestInput.primaryReleased = m_latestInput.cancelSkill = false;
    m_primaryPressedQueued = m_primaryReleasedQueued = m_cancelSkillQueued = false;
    m_skillsQueued = {};
    m_jumpQueued = false;
    m_reloadQueued = false;
    m_prediction.jumpHeld = false;
    m_prediction.jumpLoad = 0;
    m_prediction.lean = m_leanCorrection = 0;
    m_pending.clear();
    m_unsent = {};
    m_stepAccumulator = 0;
    if (m_haveState)
        present(); // Also clear the displayed pose when a failed connection no longer ticks.
    if (m_online)
        send({{"type", "stop"}, {"seq", wire::id(++m_sequence)}});
}
void Session::request(const QString &command) {
    if (m_online) {
        stop();
        send({{"type", "control"}, {"command", command}});
    }
}
void Session::setPresence(bool ready,bool selected,bool attached){
    if(m_online)send({{"type","presence"},{"ready",ready},{"selected",selected},{"attached",attached}});
}
void Session::interact() {
    if (m_online)
        send({{"type", "control"}, {"command", "interact"}});
}
void Session::configureSkills(const SkillLoadout &selection) {
    if (!m_online)
        return;
    stop();
    m_loadoutStatus = QStringLiteral("等待服务器确认…");
    send({{"type", "skill_loadout"}, {"slots", wire::encode(selection)}});
}
void Session::setAppearance(const QString &assetId) {
    if (!validAppearanceId(assetId.toStdString()))
        return;
    m_appearance = assetId;
    if (m_online)
        send({{"type", "appearance"}, {"assetId", m_appearance}});
}
void Session::apply(Snapshot state) {
    if (m_haveState && state.serial <= m_latest.serial)
        return;
    if (!state.players.count(m_id))
        throw std::runtime_error("Local player missing from snapshot");
    for (const auto &[id, player] : state.players) {
        (void)id;
        for (const auto &skill : player.skills)
            if (!skill.empty() && (!findSkill(m_skills, skill) || !player.ownedSkills.count(skill)))
                throw std::runtime_error("Unknown or unowned equipped skill");
        for (const auto &skill : player.ownedSkills)
            if (!findSkill(m_skills, skill))
                throw std::runtime_error("Unknown owned skill");
        if (!player.heldSkill.empty()) {
            const auto *spec = findSkill(m_skills, player.heldSkill);
            if (!spec || !player.ownedSkills.count(player.heldSkill) ||
                (player.primed &&
                 (player.heldFuse > spec->fuse + 1e-7)))
                throw std::runtime_error("Invalid held throwable");
        }
        for (const auto &[skill, cooldown] : player.skillCooldowns) {
            const auto *spec = findSkill(m_skills, skill);
            if (!spec || cooldown > spec->cooldown + 1e-7)
                throw std::runtime_error("Invalid skill cooldown");
        }
    }
    for (const auto &p : state.throwables)
        if (!findSkill(m_skills, p.skill))
            throw std::runtime_error("Unknown throwable skill");
    for (const auto &f : state.fields) {
        const auto *spec = findSkill(m_skills, f.skill);
        if (!spec || spec->effect != f.effect)
            throw std::runtime_error("Unknown field effect");
    }
    const auto &incoming = state.players.at(m_id);
    const auto oldLocal = m_latest.players.find(m_id);
    const bool lifeChanged =
        oldLocal != m_latest.players.end() &&
        ((incoming.hp > 0) != (oldLocal->second.hp > 0) || incoming.deaths != oldLocal->second.deaths ||
         incoming.spawnSerial != oldLocal->second.spawnSerial);
    const bool changed = !m_haveState || state.phase != m_latest.phase || lifeChanged;
    const Vec3 rendered = local() ? local()->position : Vec3{};
    const double renderedLean = local() ? local()->lean : 0;
    m_previous = changed ? state : m_latest;
    m_latest = std::move(state);
    m_sinceState = 0;
    if (changed) {
        m_pending.clear();
        m_unsent = {};
        m_stepAccumulator = 0;
        m_correction = {};
        m_jumpQueued = false;
        m_reloadQueued = false;
        m_skillsQueued = {};
        m_primaryPressedQueued = m_primaryReleasedQueued = m_cancelSkillQueued = false;
    }
    const auto &p = m_latest.players.at(m_id);
    while (!m_pending.empty() && m_pending.front().seq <= p.ack)
        m_pending.pop_front();
    m_prediction = p;
    if (m_latest.phase == Phase::Running)
        for (const auto &c : m_pending)
            simulateMovement(m_map, m_prediction, c);
    m_correction = !changed && (rendered - m_prediction.position).length() < 2
                       ? rendered - m_prediction.position
                       : Vec3{};
    m_leanCorrection = changed ? 0 : renderedLean - m_prediction.lean;
    m_haveState = true;
    present();
}
void Session::advance(double seconds, const Command &input) {
    if (!std::isfinite(seconds) || seconds <= 0 || m_failed)
        return;
    if (m_socket.state() != QAbstractSocket::UnconnectedState &&
        m_clock.elapsed() - m_lastReceive > (m_online ? 5000 : 8000)) {
        fail(QStringLiteral("服务器响应超时，请检查地址、端口和网络。"));
        return;
    }
    if (!m_online || !m_haveState)
        return;
    m_latestInput = input;
    if (m_clock.elapsed() - m_lastPing >= 1000) {
        m_lastPing = m_clock.elapsed();
        send({{"type", "ping"}, {"stamp", wire::id(Id(m_lastPing))}});
    }
    if (m_latest.phase == Phase::Running && m_latest.players.at(m_id).hp > 0) {
        m_jumpQueued = m_jumpQueued || input.jump;
        m_reloadQueued = m_reloadQueued || input.reload;
        m_primaryPressedQueued |= input.primaryPressed;
        m_primaryReleasedQueued |= input.primaryReleased;
        m_cancelSkillQueued |= input.cancelSkill;
        for (std::size_t i = 0; i < SkillSlotCount; ++i)
            m_skillsQueued[i] = m_skillsQueued[i] || input.skills[i];
        m_stepAccumulator += std::min(seconds, 0.1);
        int count = 0;
        while (m_stepAccumulator + 1e-10 >= Step && count++ < 6) {
            auto c = input;
            c.jump = c.jump || m_jumpQueued;
            c.loadJump = c.jump;
            m_jumpQueued = false;
            c.reload = m_reloadQueued;
            m_reloadQueued = false;
            c.skills = m_skillsQueued;
            c.primaryPressed = m_primaryPressedQueued;
            c.primaryReleased = m_primaryReleasedQueued;
            c.cancelSkill = m_cancelSkillQueued;
            // A press/release may both arrive between fixed simulation steps.
            // Guns consume fire, whereas melee/throwables also consume edges.
            // Use the latched press for exactly one command, not a render-only pulse.
            c.fire = c.fire || c.primaryPressed;
            m_primaryPressedQueued = m_primaryReleasedQueued = m_cancelSkillQueued = false;
            m_skillsQueued = {};
            c.seq = ++m_sequence;
            m_pending.push_back(c);
            m_unsent.append(wire::encode(c));
            simulateMovement(m_map, m_prediction, c);
            m_stepAccumulator = std::max(0.0, m_stepAccumulator - Step);
        }
        if (m_pending.size() > 180) {
            fail(QStringLiteral("操作确认积压，连接已停止。"));
            return;
        }
        m_sendAccumulator += seconds;
        if (m_sendAccumulator >= 1.0 / 30) {
            m_sendAccumulator = std::fmod(m_sendAccumulator, 1.0 / 30);
            if (!m_unsent.empty()) {
                send({{"type", "inputs"}, {"commands", m_unsent}});
                m_unsent = {};
            }
        }
    }
    m_sinceState += seconds;
    m_correction = m_correction * std::exp(-seconds * 18);
    m_leanCorrection *= std::exp(-seconds * 18);
    present();
}
void Session::present() {
    if (!m_haveState)
        return;
    m_view = m_latest;
    const double alpha = std::clamp(m_sinceState / 0.05, 0.0, 1.0);
    if (m_view.phase == Phase::Running)
        m_view.remaining = std::max(0.0, m_view.remaining - m_sinceState);
    for (auto &[id, p] : m_view.players) {
        if (id == m_id) {
            p.position = m_prediction.position + m_correction;
            p.position.y = std::max(m_map.terrainBase(p.position), p.position.y);
            p.verticalVelocity = m_prediction.verticalVelocity;
            p.grounded = m_prediction.grounded;
            p.jumpHeld = m_prediction.jumpHeld;
            p.jumpLoad = m_prediction.jumpLoad;
            if (m_view.phase == Phase::Running) {
                p.yaw = m_latestInput.yaw;
                p.pitch = m_latestInput.pitch;
            }
            p.lean = constrainedLean(m_map, p.position, p.yaw, m_prediction.lean + m_leanCorrection);
        } else {
            const auto old = m_previous.players.find(id);
            if (old != m_previous.players.end() && old->second.spawnSerial == p.spawnSerial &&
                (old->second.hp > 0) == (p.hp > 0)) {
                p.position = old->second.position + (p.position - old->second.position) * alpha;
                // Pose and root must describe the same instant in the snapshot interval.
                const auto &prev = old->second;
                if (prev.grounded && p.grounded)
                    p.jumpLoad = prev.jumpLoad + (p.jumpLoad - prev.jumpLoad) * alpha;
                else if (!prev.grounded && !p.grounded)
                    p.verticalVelocity = prev.verticalVelocity + (p.verticalVelocity - prev.verticalVelocity) * alpha;
                else if (prev.grounded && !p.grounded && p.verticalVelocity > 0)
                    p.verticalVelocity += (JumpSpeed - p.verticalVelocity) * (1 - alpha);
                else if (!prev.grounded && p.grounded && alpha < .999 && p.position.y > m_latest.players.at(id).position.y + .002) {
                    p.grounded = false;
                    p.verticalVelocity = prev.verticalVelocity - PlayerGravity * .05 * alpha;
                }
                p.lean = old->second.lean + (p.lean - old->second.lean) * alpha;
            }
        }
    }
    for (auto &t : m_view.targets)
        if (t.hp <= 0 && m_view.phase == Phase::Running)
            t.respawn = std::max(0.0, t.respawn - m_sinceState);
    for (auto &t : m_view.traces)
        t.life = std::max(0.0, t.life - m_sinceState);
    if (m_view.phase == Phase::Running) {
        for (auto &[id, player] : m_view.players) {
            (void)id;
            if (player.meleeAttacking)
                // Entry metadata is copied unchanged from the snapshot. Only
                // its clock advances: never predict/auto-queue another stroke
                // or replace a partial second-return entry with a full pose.
                player.meleeTime = std::min(meleeDuration(player.meleeStage),
                                            player.meleeTime + std::min(m_sinceState, .10));
            else if (player.melee && player.meleeStage == 1 && player.meleeSerial != 0 &&
                     player.meleeTime >= meleeDuration(1))
                player.meleeTime = std::min(meleePresentationDuration(1),
                                            player.meleeTime + std::min(m_sinceState, .10));
            if(player.cast>0)player.cast=std::max(player.heldSkill.empty()?.001:player.finish()+.0001,player.cast-std::min(m_sinceState,.05));
            if (player.hp <= 0)
                player.respawn = std::max(0., player.respawn - m_sinceState);
            for (auto &[skill, cooldown] : player.skillCooldowns) {
                (void)skill;
                cooldown = std::max(0., cooldown - m_sinceState);
            }
        }
        for (auto &field : m_view.fields)
            field.life = std::max(0., field.life - m_sinceState);
        // Interpolate observed throwable positions; never predict a bounce through cover.
        for (auto &p : m_view.throwables) {
            const auto it = std::find_if(m_previous.throwables.begin(), m_previous.throwables.end(),
                                         [&](const auto &old) { return old.id == p.id; });
            if (it != m_previous.throwables.end())
                p.position = it->position + (p.position - it->position) * alpha;
        }
    }
    // Cosmetic extrapolation stops at cover/targets; hits and ammo stay authoritative.
    for (auto &bullet : m_view.bullets) {
        double travel =
            std::min(bullet.remaining, weaponSpec(bullet.weapon).bulletSpeed * std::min(m_sinceState, .05));
        for (const auto &wall : m_map.walls)
            if (auto d = rayBox(bullet.position, bullet.ray, wall, travel))
                travel = *d;
        for (const auto &target : m_view.targets)
            if (target.hp > 0)
                for (const auto &hitbox : targetHitboxes(target.position))
                    if (auto d = rayBox(bullet.position, bullet.ray, hitbox.box, travel))
                        travel = *d;
        if (bullet.ray.y < -1e-9)
            travel = std::min(travel, std::max(0., -bullet.position.y / bullet.ray.y));
        bullet.position = bullet.position + bullet.ray * travel;
    }
}
} // namespace fps
