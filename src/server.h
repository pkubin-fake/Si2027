#pragma once
#include "wire.h"
#include <QElapsedTimer>
#include <QObject>
#include <QTcpServer>
#include <QTcpSocket>
#include <QTimer>
#include <deque>
#include <memory>

class QThread;
namespace fps {
class Server final : public QObject {
  public:
    Server(double duration = 180, std::size_t capacity = MaxPlayers, Map map = Map::training(), bool duel = false);
    ~Server() override;
    bool listen(quint16 port, const QHostAddress &address = QHostAddress::AnyIPv4);
    quint16 port() const { return m_listener.serverPort(); }
    QString error() const { return m_listener.errorString(); }
    const World &world() const { return m_world; }
    QString admin(const QString &line);
    void moveToWorkerThread(::QThread *thread);

  private:
    struct Peer {
        wire::Decoder decoder;
        Id id = 0, lastSeq = 0;
        std::deque<Command> queue;
        qint64 seen = 0, rateStart = 0;
        int rate = 0;
        bool present = false, selected = false;
        int lobbyStatus = -1;
        bool sharedDistrict = false;
    };
    void accept();
    void receive(QTcpSocket *socket);
    void handle(QTcpSocket *socket, const QJsonObject &o);
    void send(QTcpSocket *socket, const QJsonObject &o);
    void reject(QTcpSocket *socket, const QString &reason);
    void broadcast();
    void tick();
    bool control(const QString &command);
    void updateDuelPresence();
    bool duelReady() const;
    World m_world;
    QTcpServer m_listener;
    QTimer m_timer;
    QElapsedTimer m_clock;
    std::map<QTcpSocket *, std::unique_ptr<Peer>> m_peers;
    qint64 m_last = 0, m_introAt = -1;
    double m_accumulator = 0, m_broadcast = 0;
    Id m_serial = 0;
    bool m_duel=false,m_autoPaused=false;
};
} // namespace fps
