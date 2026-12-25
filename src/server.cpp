#include "server.h"
#include <QJsonArray>
#include <QThread>
#include <stdexcept>

namespace fps {
namespace {
Map prepareMap(Map map,bool duel){
    if(duel){map.duel=true;map.targets.clear();}
    map.installTables();
    return map;
}
}
Server::Server(double duration, std::size_t capacity, Map map,bool duel) : m_world(prepareMap(std::move(map),duel), duration, capacity),m_duel(duel) {
    if(duel && capacity!=2)throw std::invalid_argument("Duel requires exactly two slots");
    m_clock.start();
    m_timer.setTimerType(Qt::PreciseTimer);
    m_timer.setInterval(5);
    connect(&m_timer, &QTimer::timeout, this, [this] { tick(); });
    connect(&m_listener, &QTcpServer::newConnection, this, [this] { accept(); });
}
Server::~Server() {
    for (auto &[s, p] : m_peers) {
        (void)p;
        QObject::disconnect(s, nullptr, this, nullptr);
        s->abort();
        delete s;
    }
    m_peers.clear();
}
void Server::moveToWorkerThread(QThread *thread) {
    Q_ASSERT(thread);
    Q_ASSERT(!m_listener.isListening());
    Q_ASSERT(m_peers.empty());
    m_listener.moveToThread(thread);
    m_timer.moveToThread(thread);
    QObject::moveToThread(thread);
}
bool Server::listen(quint16 port, const QHostAddress &address) {
    if (!m_listener.listen(address, port))
        return false;
    m_last = m_clock.elapsed();
    m_timer.start();
    return true;
}
void Server::send(QTcpSocket *s, const QJsonObject &o) {
    if (s->state() != QAbstractSocket::ConnectedState)
        return;
    if (s->bytesToWrite() > wire::MaxPending) {
        s->abort();
        return;
    }
    s->write(wire::frame(o));
}
void Server::reject(QTcpSocket *s, const QString &reason) {
    send(s, {{"type", "error"}, {"message", reason}});
    s->disconnectFromHost();
}
void Server::accept() {
    while (m_listener.hasPendingConnections()) {
        auto *s = m_listener.nextPendingConnection();
        s->setSocketOption(QAbstractSocket::LowDelayOption, 1);
        s->setReadBufferSize(wire::MaxFrame * 2 + 8);
        // Allow a small bounded handshake queue even when the player room is full.
        // Closing before consuming hello can reset TCP on Windows and lose the
        // rejection frame. Ordinary full-room clients are rejected in handle().
        if (m_peers.size() >= m_world.capacity() + 8) {
            s->abort();
            s->deleteLater();
            continue;
        }
        auto p = std::make_unique<Peer>();
        p->seen = m_clock.elapsed();
        m_peers.emplace(s, std::move(p));
        connect(s, &QTcpSocket::readyRead, this, [this, s] { receive(s); });
        connect(s, &QTcpSocket::disconnected, this, [this, s] {
            auto it = m_peers.find(s);
            if (it != m_peers.end()) {
                if(m_duel)m_world.stop(it->second->id,it->second->lastSeq);
                else m_world.leave(it->second->id);
                m_peers.erase(it);
                updateDuelPresence();
            }
            s->deleteLater();
            broadcast();
        });
    }
}
void Server::receive(QTcpSocket *s) {
    try {
        auto it = m_peers.find(s);
        if (it == m_peers.end())
            return;
        auto &p = *it->second;
        p.seen = m_clock.elapsed();
        if (p.seen - p.rateStart >= 1000) {
            p.rateStart = p.seen;
            p.rate = 0;
        }
        const auto messages = p.decoder.feed(s->readAll());
        p.rate += messages.size();
        if (p.rate > 250)
            throw std::runtime_error("Message rate exceeded");
        for (const auto &o : messages) {
            if (!m_peers.count(s))
                return;
            handle(s, o);
            if (s->state() != QAbstractSocket::ConnectedState)
                return;
        }
    } catch (const std::exception &e) {
        reject(s, QString::fromUtf8(e.what()));
    }
}
void Server::handle(QTcpSocket *s, const QJsonObject &o) {
    auto &p = *m_peers.at(s);
    const auto type = o["type"].toString();
    if (!p.id) {
        if (type != "hello" || o["game"].toString() != wire::Game || o["version"].toInt(-1) != wire::Version)
            throw std::runtime_error("需要 Boundary FPS 3D / 协议 16，服务器和客户端必须一起更新。");
        const auto name = o["name"].toString().trimmed();
        if (name.isEmpty() || name.size() > 24)
            throw std::runtime_error("玩家名长度必须为 1～24 字符。");
        for (const auto c : name)
            if (c.category() == QChar::Other_Control)
                throw std::runtime_error("玩家名包含控制字符。");
        const int slot=o["slot"].toInt();
        if(m_duel){
            if(slot<1 || slot>2)throw std::runtime_error("双人房间需要玩家槽位1或2。");
            for(const auto &[socket,peer]:m_peers)
                if(socket!=s && peer->id==Id(slot))throw std::runtime_error("该玩家槽位已连接。");
        }
        if (!m_duel && m_world.state().players.size() >= m_world.capacity())
            throw std::runtime_error("房间已满。");
        p.id = m_duel?m_world.claimDuelSlot(Id(slot),name.toStdString()):m_world.join(name.toStdString());
        if (!p.id)
            throw std::runtime_error("本轮已经开始，请等待服务器返回准备状态。");
        p.sharedDistrict = o["district"].toString() == wire::districtFingerprint();
        send(s, {{"type", "welcome"},
                 {"game", wire::Game},
                 {"version", wire::Version},
                 {"capacity", int(m_world.capacity())},
                 {"id", wire::id(p.id)},
                 {"duel",m_duel},
                 {"map", wire::encode(m_world.map(),p.sharedDistrict)},
                 {"skills", wire::encode(m_world.skills())},
                 {"duration", m_world.duration()}});
        broadcast();
        if(m_duel)qInfo("DUEL_JOIN slot=%d",slot);
        return;
    }
    if(type=="presence" && m_duel){
        if(!o["ready"].isBool())throw std::runtime_error("Invalid presence");
        const bool ready=o["ready"].toBool();
        if(p.present!=ready)qInfo("DUEL_PRESENCE slot=%llu ready=%d",(unsigned long long)p.id,ready?1:0);
        p.selected=o["selected"].toBool(ready);
        p.present=ready && p.selected;
        p.lobbyStatus=p.selected ? 2 : (o["attached"].isBool() ? int(o["attached"].toBool()) : -1);
        if(!ready){p.queue.clear();m_world.stop(p.id,p.lastSeq);}
        updateDuelPresence();broadcast();
    } else if (type == "inputs") {
        if (!o["commands"].isArray() || o["commands"].toArray().size() > 16)
            throw std::runtime_error("Invalid input batch");
        for (const auto &v : o["commands"].toArray()) {
            const Command c = wire::command(v.toObject());
            if (c.seq <= p.lastSeq)
                throw std::runtime_error("Input sequence must increase");
            p.lastSeq = c.seq;
            if (m_world.state().phase == Phase::Running && m_world.state().players.at(p.id).hp > 0)
                p.queue.push_back(c);
            else
                m_world.acknowledge(p.id, c.seq);
        }
        if (p.queue.size() > 120)
            throw std::runtime_error("Input queue overflow");
    } else if (type == "stop") {
        const Id seq = wire::readId(o["seq"]);
        if (seq <= p.lastSeq)
            throw std::runtime_error("Invalid stop sequence");
        p.lastSeq = seq;
        p.queue.clear();
        m_world.stop(p.id, seq);
    } else if (type == "appearance") {
        if (!o["assetId"].isString() || !m_world.setAppearance(p.id, o["assetId"].toString().toStdString()))
            throw std::runtime_error("Invalid character appearance ID");
        broadcast();
    } else if (type == "skill_loadout") {
        const auto selection = wire::loadout(o["slots"]);
        std::string message;
        const bool ok = m_world.configureSkills(p.id, selection, message);
        send(s, {{"type", "loadout_result"}, {"ok", ok}, {"message", QString::fromStdString(message)}});
        broadcast();
    } else if (type == "ping")
        send(s, {{"type", "pong"}, {"stamp", wire::id(wire::readId(o["stamp"]))}});
    else if (type == "control") {
        const auto c = o["command"].toString();
        if (c == "interact") {
            const bool wasOpen=m_world.map().doorOpen;
            if (!m_world.interact(p.id)) {
                send(s, {{"type", "notice"}, {"message", QStringLiteral("靠近并看向桌上的装备或门，再按 F。")}});
                return;
            }
            if(wasOpen==m_world.map().doorOpen){broadcast();return;}
            for (auto &[socket, peer] : m_peers)
                if (peer->id)
                    send(socket, {{"type", "map"}, {"map", wire::encode(m_world.map(),peer->sharedDistrict)}});
            broadcast();
            return;
        }
        if (c != "start" && c != "pause" && c != "resume" && c != "ready") {
            send(s, {{"type", "notice"},
                     {"message", QStringLiteral("客户端不能修改时限；请在服务器终端设置。")}});
            return;
        }
        if (!control(c))
            send(s, {{"type", "notice"}, {"message", QStringLiteral("当前状态不能执行该操作。")}});
        broadcast();
    } else
        throw std::runtime_error("Unexpected client message");
}
bool Server::control(const QString &command) {
    if(m_duel && (command=="start" || command=="resume") && !duelReady())return false;
    if(m_duel && (command=="pause" || command=="ready"))m_autoPaused=false;
    if (!m_world.control(command.toStdString()))
        return false;
    for (auto &[s, p] : m_peers) {
        (void)s;
        p->queue.clear();
        m_world.stop(p->id, p->lastSeq);
    }
    return true;
}
bool Server::duelReady() const{
    bool playerReady[2]={false,false};
    for(const auto &[socket,p]:m_peers){(void)socket;if(p->id>=1&&p->id<=2&&p->present)playerReady[p->id-1]=true;}
    return playerReady[0]&&playerReady[1];
}
void Server::updateDuelPresence(){
    if(!m_duel)return;
    const auto phase=m_world.state().phase;
    // Both renderers and the server run under the same WSL monotonic clock.
    if(phase==Phase::Ready){
        unsigned selected=0;
        for(auto &[sock,p]:m_peers)
            if(p->id && p->selected)selected|=1u<<(p->id-1);
        if(selected!=3 && m_introAt>=0){
            m_introAt=-1;
            qInfo("DUEL_COUNTDOWN_CANCEL");
        }else if(selected==3 && m_introAt<0 && !duelReady()){
            m_introAt=m_clock.msecsSinceReference()+m_clock.elapsed()+3000;
            qInfo("DUEL_COUNTDOWN duration_ms=3000 start=%lld",(long long)m_introAt);
        }
    }else m_introAt=-1;
    if(!duelReady()){
        if(phase==Phase::Running){control("pause");m_autoPaused=true;qInfo("DUEL_PAUSED missing_player=1");}
    }else if(phase==Phase::Ready){control("start");qInfo("DUEL_STARTED players=2");}
    else if(phase==Phase::Paused && m_autoPaused){control("resume");m_autoPaused=false;qInfo("DUEL_RESUMED players=2");}
}
void Server::broadcast() {
    auto snapshot = m_world.state();
    snapshot.serial = ++m_serial;
    auto message = wire::encode(snapshot);
    if(m_duel)message["introAt"]=double(m_introAt);
    if(m_duel && snapshot.phase==Phase::Ready){
        int status[2]={0,0};
        for(const auto &entry:m_peers){
            const auto &peer=*entry.second;
            if(peer.id==1 || peer.id==2)status[peer.id-1]=peer.lobbyStatus;
        }
        message["duelStatus"]=QJsonArray{status[0],status[1]};
    }
    // Explicit full-state practice mode. Visual occlusion is NOT a confidentiality boundary.
    std::vector<QTcpSocket *> sockets;
    for (auto &[s, p] : m_peers)
        if (p->id)
            sockets.push_back(s);
    for (auto *s : sockets)
        if (m_peers.count(s))
            send(s, message);
}
void Server::tick() {
    updateDuelPresence();
    const auto now = m_clock.elapsed();
    const double elapsed = std::min(0.1, double(now - m_last) / 1000);
    m_last = now;
    m_accumulator += elapsed;
    while (m_accumulator + 1e-10 >= Step) {
        std::map<Id, Command> commands;
        for (auto &[s, p] : m_peers) {
            (void)s;
            if (!p->queue.empty()) {
                commands.emplace(p->id, p->queue.front());
                p->queue.pop_front();
            }
        }
        m_world.step(commands);
        for (auto &[socket, peer] : m_peers) {
            (void)socket;
            const auto player = m_world.state().players.find(peer->id);
            if (player != m_world.state().players.end() && player->second.hp <= 0) {
                peer->queue.clear();
                m_world.acknowledge(peer->id, peer->lastSeq);
            }
        }
        m_accumulator = std::max(0.0, m_accumulator - Step);
    }
    m_broadcast += elapsed;
    const double broadcastInterval=m_duel?Step:.05;
    if (m_broadcast >= broadcastInterval) {
        m_broadcast = std::fmod(m_broadcast, broadcastInterval);
        broadcast();
    }
    std::vector<QTcpSocket *> expired;
    for (auto &[s, p] : m_peers)
        if (now - p->seen > (p->id ? 10000 : 3000))
            expired.push_back(s);
    for (auto *s : expired)
        s->abort();
}
QString Server::admin(const QString &line) {
    const auto words = line.simplified().split(' ', Qt::SkipEmptyParts);
    if (words.empty())
        return {};
    const auto c = words.front().toLower();
    if (c == "help")
        return QStringLiteral("status | start | pause | resume | ready | minutes 1..30 | quit");
    if (c == "status")
        return QStringLiteral("玩家 %1/%2，阶段 %3，剩余 %4 秒，时限 %5 分钟（全状态练习模式）")
            .arg(m_world.state().players.size())
            .arg(m_world.capacity())
            .arg(int(m_world.state().phase))
            .arg(m_world.state().remaining, 0, 'f', 1)
            .arg(m_world.duration() / 60, 0, 'f', 0);
    if (c == "minutes" && words.size() == 2) {
        bool ok = false;
        const int n = words[1].toInt(&ok);
        if (ok && n >= 1 && n <= 30 && m_world.setDuration(n * 60)) {
            std::vector<QTcpSocket *> sockets;
            for (auto &[s, p] : m_peers)
                if (p->id)
                    sockets.push_back(s);
            for (auto *s : sockets)
                if (m_peers.count(s))
                    send(s, {{"type", "config"}, {"duration", m_world.duration()}});
            broadcast();
            return QStringLiteral("时限已修改，下一次 start 开始计时。");
        }
        return QStringLiteral("修改失败：先 ready，分钟数须为 1～30。");
    }
    if (control(c)) {
        broadcast();
        return QStringLiteral("已执行 %1").arg(c);
    }
    return QStringLiteral("无法执行；输入 help 查看命令。");
}
} // namespace fps
