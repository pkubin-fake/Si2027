#pragma once
#include "world.h"
#include <QByteArray>
#include <QJsonObject>
#include <QVector>

namespace fps::wire {
constexpr int Version = 16;
constexpr const char *Game = "BOUNDARY_FPS_3D";
constexpr int MaxFrame = 256 * 1024;
constexpr int MaxPending = 512 * 1024;
QByteArray frame(const QJsonObject &message);
class Decoder {
  public:
    QVector<QJsonObject> feed(const QByteArray &bytes);

  private:
    QByteArray m_buffer;
};
QString id(Id value);
Id readId(const QJsonValue &value);
double number(const QJsonObject &o, const char *key, double low, double high);
QJsonArray encode(const SkillCatalog &);
SkillCatalog skills(const QJsonValue &);
QJsonArray encode(const SkillLoadout &);
SkillLoadout loadout(const QJsonValue &);
QJsonObject encode(const Command &command);
Command command(const QJsonObject &message);
QString districtFingerprint();
QJsonObject encode(const Map &map, bool sharedDistrict = false);
Map map(const QJsonObject &message);
QJsonObject encode(const Snapshot &state);
Snapshot state(const QJsonObject &message, const Map *arena = nullptr);
} // namespace fps::wire
