#include "gamewidget.h"
#include <QPainter>
namespace fps {
void GameWidget::drawThrowPreview() {
    const auto *local = m_session.local();
    if (!local || local->hp <= 0 || !controlsActive() || m_menu || m_calibrating)
        return;
    const auto *skill = findSkill(m_session.skills(), local->heldSkill);
    if (!skill)
        return;
    auto player = *local;
    player.yaw = m_yaw;
    player.pitch = m_pitch;
    const auto path = predictThrow(m_session.map(), m_session.view(), player, *skill);
    const QVector3D color = player.primed ? QVector3D{1.f, .40f, .20f} : QVector3D{.22f, .90f, .80f};
    auto qv = [](Vec3 p) { return QVector3D(float(p.x), float(p.y), float(p.z)); };
    for (std::size_t i = 1; i < path.points.size(); ++i)
        if ((path.points[i - 1] - m_eye).length() > .8 &&
            (path.points[i] - path.points[i - 1]).length() > .005)
            draw("cylinder",
                 visual::segment(qv(path.points[i - 1]), qv(path.points[i]),
                                 float(std::clamp((path.points[i] - m_eye).length() * .0005, .012, .07))),
                 color, 1);
    auto ring = [&](Vec3 point, QVector3D tint, double radius) {
        const auto end = qv(point);
        for (int i = 0; i < 24; ++i) {
            const double a = i * 2 * Pi / 24, b = (i + 1) * 2 * Pi / 24;
            draw("cylinder",
                 visual::segment(
                     end + QVector3D(float(std::cos(a) * radius), .03f, float(std::sin(a) * radius)),
                     end + QVector3D(float(std::cos(b) * radius), .03f, float(std::sin(b) * radius)), .026f),
                 tint, 1);
        }
    };
    if (path.landing)
        ring(*path.landing, {.22f, .95f, .85f}, .7);
    if (!path.points.empty()) {
        const auto end = qv(path.points.back());
        const auto tint = path.clipped     ? QVector3D{.6f, .6f, .6f}
                          : path.explosion ? QVector3D{1.f, .42f, .15f}
                                           : QVector3D{.22f, .95f, .85f};
        draw("sphere", visual::transform(end, {.23f, .23f, .23f}), tint, 1);
        if (path.explosion)
            ring(path.points.back(), tint, .4);
    }
}
void GameWidget::throwableHud(QPainter &p) {
    const auto *local = m_session.local();
    if (!local)
        return;
    p.setFont(QFont("Sans Serif", 10, QFont::Bold));
    const QRectF health(width() - 240, 102, 220, 34);
    p.fillRect(health, QColor(8, 22, 30, 220));
    p.setPen(local->hp > 30 ? QColor("#91e4bc") : QColor("#ff8266"));
    p.drawText(health, Qt::AlignCenter,
               QStringLiteral("生命 %1 / 100　·　死亡 %2").arg(local->hp, 0, 'f', 0).arg(local->deaths));
    if (local->hp <= 0) {
        // The brief edge feedback is shared with normal hits; never cover the whole scene in red.
        const QRectF box(width() / 2. - 260, 148, 520, 76);
        p.fillRect(box, QColor(25, 12, 18, 245));
        p.setPen(QColor("#ffd4c9"));
        p.drawText(box, Qt::AlignCenter,
                   (m_touchEnabled ? QStringLiteral("你已被击败 · %1 秒后重新选点复活\n复活后重新触摸摇杆或滑动场景")
                                   : QStringLiteral("你已被击败 · %1 秒后重新选点复活\n复活后点击场景重新捕获鼠标"))
                       .arg(local->respawn, 0, 'f', 1));
        return;
    }
    const auto *skill = findSkill(m_session.skills(), local->heldSkill);
    if (!skill)
        return;
    const QRectF panel(width() / 2. - 280, m_touchEnabled ? 145 : height() - 185, 560, 68);
    p.fillRect(panel, QColor(7, 24, 32, 235));
    p.setPen(local->primed ? QColor("#ff9d73") : QColor("#8be8d9"));
    const QString action =
        skill->effect == SkillEffect::Smoke ? (m_touchEnabled ? QStringLiteral("点击攻击投出；收起键取消") : QStringLiteral("左键点击投出；数字键收起"))
        : local->primed ? (m_touchEnabled ? QStringLiteral("已拉环：剩余 %1 秒！松开攻击投出") : QStringLiteral("已拉环：剩余 %1 秒！松开左键投出")).arg(local->heldFuse, 0, 'f', 2)
                        : (m_touchEnabled ? QStringLiteral("按住攻击拉环，松开投出；收起键取消") : QStringLiteral("按住左键拉环，松开投出；数字键收起"));
    p.drawText(panel.adjusted(8, 3, -8, -30), Qt::AlignCenter,
               QStringLiteral("手持 %1　·　%2").arg(QString::fromStdString(skill->name), action));
    p.setFont(QFont("Sans Serif", 9));
    p.drawText(panel.adjusted(8, 34, -8, -4), Qt::AlignCenter,
               skill->effect == SkillEffect::Smoke
                   ? QStringLiteral("烟雾短抛 · 青圈：落地展开烟幕；不使用手雷远投力度")
                   : QStringLiteral("青圈：首次触地 · 橙点：爆点；平视平抛，抬头远投，落地弱弹"));
}
} // namespace fps
