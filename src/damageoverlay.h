#pragma once
#include <QPainter>
#include <QRadialGradient>
#include <algorithm>

namespace fps::visual {
inline void paintDamageOverlay(QPainter &p, const QRectF &viewport, double strength) {
    if (strength <= 0 || viewport.width() <= 0 || viewport.height() <= 0)
        return;
    p.save();
    p.translate(viewport.center());
    p.scale(viewport.width() / 2, viewport.height() / 2);
    QRadialGradient red(QPointF(0, 0), 1);
    red.setColorAt(0, QColor(225, 18, 25, 0));
    red.setColorAt(.65, QColor(225, 18, 25, 0));
    red.setColorAt(1, QColor(225, 18, 25, int(100 * std::clamp(strength, 0., 1.))));
    p.fillRect(QRectF(-1, -1, 2, 2), red);
    p.restore();
}
} // namespace fps::visual
