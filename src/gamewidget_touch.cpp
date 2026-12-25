#include "equipment.h"
#include "gamewidget.h"
#include <QApplication>
#include <QComboBox>
#include <QDoubleSpinBox>
#include <QEventPoint>
#include <QFormLayout>
#include <QLabel>
#include <QPainter>
#include <QPointingDevice>
#include <QPushButton>
#include <QSignalBlocker>
#include <QSlider>
#include <QTouchEvent>
#include <QVBoxLayout>
#include <cmath>

namespace fps {
bool GameWidget::touchPlayable() const {
    const auto *player = m_session.local();
    return m_ready && !m_menu && !m_characterPreview && !m_calibrating && m_session.online() &&
           m_session.view().phase == Phase::Running && player && player->hp > 0;
}

void GameWidget::setTouchControls(bool enabled) {
    setControlMode(enabled ? ControlMode::Touch : ControlMode::Mouse);
}

void GameWidget::setControlMode(ControlMode mode) {
    release();
    m_controlMode = mode;
    appSettings().setValue("input/controlMode", int(mode));
    m_touchEnabled = mode == ControlMode::Touch;
    if (mode == ControlMode::Auto)
        for (const auto *device : QInputDevice::devices())
            if (device->type() == QInputDevice::DeviceType::TouchScreen)
                m_touchEnabled = true;
    layoutButtons();
    update();
}

void GameWidget::layoutTouchControls() {
    const bool hadTouches = m_touch.active();
    const double scale = std::clamp(std::min(width() / 960., height() / 600.), .8, 1.6);
    std::vector<TouchControl> controls;
    auto circle = [&](TouchAction action, double x, double y, double radius) {
        controls.push_back({action, QRectF(x - radius, y - radius, radius * 2, radius * 2), true});
    };
    circle(TouchAction::Move, 112 * scale, height() - 160 * scale, 76 * scale);
    circle(TouchAction::Fire, width() - 100 * scale, height() - 170 * scale, 58 * scale);
    circle(TouchAction::Scope, width() - 220 * scale, height() - 170 * scale, 34 * scale);
    circle(TouchAction::Jump, width() - 100 * scale, height() - 285 * scale, 34 * scale);
    circle(TouchAction::Reload, width() - 220 * scale, height() - 260 * scale, 34 * scale);
    circle(TouchAction::LeanLeft, width() - 240 * scale, height() - 360 * scale, 34 * scale);
    circle(TouchAction::LeanRight, width() - 145 * scale, height() - 360 * scale, 34 * scale);
    circle(TouchAction::SkillV, 240 * scale, height() - 150 * scale, 28 * scale);
    circle(TouchAction::SkillG, 310 * scale, height() - 150 * scale, 28 * scale);
    circle(TouchAction::CancelSkill, 240 * scale, height() - 240 * scale, 28 * scale);
    const double buttonWidth = 64 * scale, gap = 7 * scale;
    const double left = (width() - 5 * buttonWidth - 4 * gap) / 2;
    for (int i = 0; i < 5; ++i)
        controls.push_back(
            {TouchAction(int(TouchAction::Weapon1) + i),
             QRectF(left + i * (buttonWidth + gap), height() - 50 - 46 * scale, buttonWidth, 40 * scale),
             false});
    bool changed = m_touchControls.size() != controls.size();
    for (std::size_t i = 0; !changed && i < controls.size(); ++i)
        changed = m_touchControls[i].rect != controls[i].rect;
    const bool hadUiTouches = !m_touchUiButtons.empty();
    if (changed)
        ++m_captureTicket; // Also invalidate an already queued toolbar click after resize.
    m_touchControls = controls;
    // setLayout is a no-op for identical geometry. A real resize cancels owners:
    // fingers must lift and land again rather than act against stale geometry.
    m_touch.setLayout(controls, QRectF(0, 88, width(), std::max(0, height() - 138)));
    if ((hadTouches && !m_touch.active()) || (hadUiTouches && changed))
        release();
}

void GameWidget::applyTouchDelta(QPointF delta) {
    if (!m_touchDriving || !touchPlayable() || !std::isfinite(delta.x()) || !std::isfinite(delta.y()))
        return;
    const double zoom = 1. + (weaponSpec(m_selectedWeapon).zoom - 1.) * m_aim.weight();
    // A fraction of screen width produces the same turn at any screen resolution.
    const double sensitivity = m_touchSensitivity * 960. / std::max(1, width()) / zoom;
    m_yaw = std::remainder(m_yaw + delta.x() * sensitivity, 360.);
    m_pitch = std::clamp(m_pitch - delta.y() * sensitivity, -85., 85.);
}

void GameWidget::consumeTouchInput() {
    const auto pressed = m_touch.takePressed();
    const auto released = m_touch.takeReleased();
    const auto delta = m_touch.takeLookDelta();
    if (!m_touchDriving || !touchPlayable())
        return;
    applyTouchDelta(delta);
    for (const auto action : pressed) {
        switch (action) {
        case TouchAction::Fire:
            m_primaryPressed = true;
            break;
        case TouchAction::Scope:
            toggleScope();
            break;
        case TouchAction::Jump:
            m_jumpRequested = true;
            break;
        case TouchAction::Reload:
            if (!m_melee) {
                m_reloadRequested = true;
                m_scoped = false;
            }
            break;
        case TouchAction::SkillV:
        case TouchAction::SkillG: {
            const int key = action == TouchAction::SkillV ? Qt::Key_V : Qt::Key_G;
            for (std::size_t i = 0; i < SkillSlotCount; ++i)
                if (int(SkillKeys[i]) == key)
                    m_skillRequested[i] = true;
            m_scoped = false;
            break;
        }
        case TouchAction::CancelSkill:
            m_cancelSkillRequested = true;
            break;
        default:
            if (action >= TouchAction::Weapon1 && action <= TouchAction::Weapon5) {
                const int slot = int(action) - int(TouchAction::Weapon1) + 1;
                if (slot == MeleeSlot)
                    selectMelee();
                else if (const auto kind = slotWeapon(slot))
                    selectWeapon(*kind);
            }
            break;
        }
    }
    for (const auto action : released)
        if (action == TouchAction::Fire)
            m_primaryReleased = true;
}

bool GameWidget::handleTouch(QEvent *event) {
    // Accept even ignored game touches: Qt must not turn a finger into a click
    // that unexpectedly captures the desktop pointer or fires a second time.
    event->accept();
    if (event->type() == QEvent::TouchCancel) {
        if (m_touchDriving || m_touch.active() || !m_touchUiButtons.empty())
            release();
        else
            ++m_captureTicket; // Ignore unrelated cancelled touches in keyboard/mouse play.
        return true;
    }
    const auto *touchEvent = static_cast<QTouchEvent *>(event);
    QSet<int> uiPoints;
    // The parent accepts the complete multi-touch gesture. Route its existing
    // toolbar explicitly, including a second finger landing during movement.
    // Never enter a modal dialog from inside Qt's touch dispatch stack.
    for (const auto &point : touchEvent->points()) {
        const auto found = m_touchUiButtons.find(point.id());
        if (found != m_touchUiButtons.end()) {
            auto *button = found->second;
            uiPoints.insert(point.id());
            const bool inside = button->geometry().contains(point.position().toPoint());
            if (point.state() == QEventPoint::State::Released) {
                button->setDown(false);
                m_touchUiButtons.erase(found);
                if (inside && button->isEnabled()) {
                    const auto ticket = m_captureTicket;
                    QTimer::singleShot(0, this, [this, button, ticket] {
                        if (ticket == m_captureTicket && button->isEnabled())
                            button->click();
                    });
                }
            } else {
                button->setDown(inside && button->isEnabled());
            }
        } else if (point.state() == QEventPoint::State::Pressed) {
            for (auto *button : {m_start, m_pause, m_readyButton, m_settings})
                if (button && button->isEnabled() &&
                    button->geometry().contains(point.position().toPoint())) {
                    m_touchUiButtons.emplace(point.id(), button);
                    button->setDown(true);
                    uiPoints.insert(point.id());
                    break;
                }
        }
    }
    if (m_controlMode == ControlMode::Mouse || m_menu || m_characterPreview)
        return true;
    if (!m_touchEnabled) {
        m_touchEnabled = true; // Auto mode also handles a late-discovered touchscreen.
        layoutButtons();
    }
    if (!touchPlayable()) {
        if (m_touchDriving || m_touch.active())
            release();
        return true;
    }
    if (!m_touchDriving) {
        bool gamePress = false;
        for (const auto &point : touchEvent->points())
            gamePress = gamePress ||
                        (!uiPoints.contains(point.id()) && point.state() == QEventPoint::State::Pressed &&
                         std::isfinite(point.position().x()) && std::isfinite(point.position().y()) &&
                         QRectF(0, 88, width(), std::max(0, height() - 138)).contains(point.position()));
        if (!gamePress)
            return true;
        release(); // Touch never calls XGrabPointer / Raw Input / a cursor warp.
        m_touchDriving = true;
        m_mouseMessage.clear();
        setFocus(Qt::OtherFocusReason);
    }
    // Released IDs free owners before new IDs are assigned in the same frame.
    for (const auto &point : touchEvent->points())
        if (!uiPoints.contains(point.id()) && point.state() == QEventPoint::State::Released)
            m_touch.release(point.id());
    // Allocate every new owner before accumulating deltas: Look priority must
    // not depend on whether Qt lists a moving Fire finger before a new Look.
    for (const auto &point : touchEvent->points())
        if (!uiPoints.contains(point.id()) && point.state() == QEventPoint::State::Pressed)
            m_touch.press(point.id(), point.position());
    for (const auto &point : touchEvent->points())
        if (!uiPoints.contains(point.id()) && point.state() == QEventPoint::State::Updated)
            m_touch.move(point.id(), point.position());
    consumeTouchInput();
    if (event->type() == QEvent::TouchEnd) {
        // TouchEnd closes the complete Qt gesture, even if a platform omits a
        // final per-point release. Unlike TouchCancel, this is a real release.
        if (m_touch.held(TouchAction::Fire))
            m_primaryReleased = true;
        m_touch.reset();
        for (const auto &[id, button] : m_touchUiButtons) {
            (void)id;
            button->setDown(false);
        }
        m_touchUiButtons.clear();
    }
    update();
    return true;
}

void GameWidget::paintTouchControls(QPainter &p) {
    if (!m_touchEnabled || m_characterPreview || m_menu)
        return;
    p.save();
    p.setRenderHint(QPainter::Antialiasing);
    const bool enabled = touchPlayable();
    p.setOpacity(enabled ? 1. : .45);
    const double scale = std::clamp(std::min(width() / 960., height() / 600.), .8, 1.6);
    QFont font("Sans Serif");
    font.setPixelSize(int(15 * scale));
    font.setBold(true);
    p.setFont(font);
    const auto *player = m_session.local();
    for (const auto &control : m_touchControls) {
        const auto action = control.action;
        QFont controlFont = font;
        if (action == TouchAction::SkillV || action == TouchAction::SkillG)
            controlFont.setPixelSize(int(std::max(11., 12 * scale)));
        p.setFont(controlFont);
        const bool held = m_touch.held(action);
        bool selected = held || (action == TouchAction::Scope && m_scoped);
        if (action >= TouchAction::Weapon1 && action <= TouchAction::Weapon5) {
            const int slot = int(action) - int(TouchAction::Weapon1) + 1;
            selected = slot == (m_melee ? MeleeSlot : weaponSlot(m_selectedWeapon));
        }
        p.setPen(QPen(selected ? QColor(135, 239, 215, 235) : QColor(153, 195, 207, 160), 1.5));
        p.setBrush(selected ? QColor(33, 106, 108, 155) : QColor(9, 26, 40, 115));
        if (control.circular)
            p.drawEllipse(control.rect);
        else
            p.drawRoundedRect(control.rect, 7, 7);
        if (action == TouchAction::Move) {
            const auto center = control.rect.center();
            const double deadRadius = control.rect.width() * .5 * .22;
            p.setPen(QPen(QColor(156, 192, 201, 100), 1, Qt::DashLine));
            p.setBrush(Qt::NoBrush);
            p.drawEllipse(center, deadRadius, deadRadius);
            p.setPen(Qt::NoPen);
            p.setBrush(QColor(135, 226, 210, held ? 180 : 95));
            p.drawEllipse(m_touch.stickPosition(), 25 * scale, 25 * scale);
            p.setPen(QColor(222, 242, 241, 210));
            p.drawText(control.rect.adjusted(0, 0, 0, -control.rect.height() + 24 * scale), Qt::AlignCenter,
                       QStringLiteral("移动"));
            continue;
        }
        QString label;
        switch (action) {
        case TouchAction::Fire:
            label = player && !player->heldSkill.empty() ? QStringLiteral("投掷\n按住/松开")
                    : m_melee                            ? QStringLiteral("挥刀")
                                                         : QStringLiteral("攻击");
            break;
        case TouchAction::Scope:
            label = m_scoped ? QStringLiteral("关镜") : QStringLiteral("开镜");
            break;
        case TouchAction::Jump:
            label = QStringLiteral("跳跃");
            break;
        case TouchAction::Reload:
            label = QStringLiteral("换弹");
            break;
        case TouchAction::LeanLeft:
            label = QStringLiteral("左探头");
            break;
        case TouchAction::LeanRight:
            label = QStringLiteral("右探头");
            break;
        case TouchAction::CancelSkill:
            label = QStringLiteral("收起");
            break;
        case TouchAction::SkillV:
        case TouchAction::SkillG: {
            const int key = action == TouchAction::SkillV ? Qt::Key_V : Qt::Key_G;
            label = QString(QChar(key));
            if (player)
                for (std::size_t i = 0; i < SkillSlotCount; ++i)
                    if (int(SkillKeys[i]) == key)
                        if (const auto *skill = findSkill(m_session.skills(), player->skills[i])) {
                            label += "\n" + QString::fromStdString(skill->name);
                            const auto cd = player->skillCooldowns.find(skill->id);
                            if (cd != player->skillCooldowns.end() && cd->second > .01)
                                label += QStringLiteral("\n%1s").arg(cd->second, 0, 'f', 0);
                        }
            break;
        }
        default: {
            const QStringList weapons{QStringLiteral("1 狙击"), QStringLiteral("2 冲锋"),
                                      QStringLiteral("3 信条"), QStringLiteral("4 手枪"),
                                      QStringLiteral("5 步枪")};
            if (action >= TouchAction::Weapon1 && action <= TouchAction::Weapon5)
                label = weapons[int(action) - int(TouchAction::Weapon1)];
            break;
        }
        }
        p.setPen(QColor(230, 246, 246, 235));
        p.drawText(control.rect.adjusted(2, 2, -2, -2), Qt::AlignCenter, label);
    }
    p.restore();
}

QWidget *GameWidget::touchSettings(QWidget *parent) {
    auto *page = new QWidget(parent);
    auto *form = new QFormLayout(page);
    auto *mode = new QComboBox(page);
    mode->setObjectName("controlMode");
    mode->addItems({QStringLiteral("自动：检测触屏或首次触摸后显示"),
                    QStringLiteral("触屏：始终显示屏幕按键"), QStringLiteral("键鼠：隐藏屏幕按键")});
    mode->setCurrentIndex(int(m_controlMode));
    connect(mode, qOverload<int>(&QComboBox::currentIndexChanged), page,
            [this](int index) { setControlMode(ControlMode(index)); });
    form->addRow(QStringLiteral("输入模式"), mode);
    auto *slider = new QSlider(Qt::Horizontal, page);
    slider->setObjectName("touchSensitivitySlider");
    slider->setRange(3, 120);
    slider->setValue(int(std::lround(m_touchSensitivity * 100)));
    auto *value = new QDoubleSpinBox(page);
    value->setObjectName("touchSensitivity");
    value->setRange(.03, 1.2);
    value->setDecimals(2);
    value->setSingleStep(.01);
    value->setValue(m_touchSensitivity);
    auto change = [this](double sensitivity) {
        m_touchSensitivity = std::clamp(sensitivity, .03, 1.2);
        appSettings().setValue("touch/sensitivity", m_touchSensitivity);
    };
    connect(slider, &QSlider::valueChanged, page, [change, value](int step) {
        change(step / 100.);
        const QSignalBlocker blocker(value);
        value->setValue(step / 100.);
    });
    connect(value, qOverload<double>(&QDoubleSpinBox::valueChanged), page,
            [change, slider](double sensitivity) {
                change(sensitivity);
                const QSignalBlocker blocker(slider);
                slider->setValue(int(std::lround(sensitivity * 100)));
            });
    form->addRow(QStringLiteral("触屏转向：慢 → 快"), slider);
    form->addRow(QStringLiteral("触屏灵敏度（独立保存）"), value);
    auto *help = new QLabel(
        QStringLiteral("左摇杆：首次落在圆内才接管；偏离中心22%半径后匀速移动，滑出圆仍跟踪，松手停止。\n\n"
                       "空白场景：滑动转向，可反复抬手继续；攻击键：按住攻击，也可拖动瞄准。"
                       "同时有空白处瞄准手指时，只采用它的转向，避免两指叠加。\n\n"
                       "左/右探头按住生效；跳跃、换弹、开/关镜、装备和V/G技能点按。"
                       "烟雾点击攻击投出；手雷按住攻击拉环、松开投出，3秒引信不变。\n\n"
                       "触屏不捕获鼠标。真实鼠标点击场景仍可切回原键鼠操作，"
                       "WASD、Q/E、1～5、空格、R、V/G保持原样。"
                       "失焦、暂停、死亡、断线、旋转/缩放窗口、系统取消触摸均清理操作。\n\n"
                       "需要触屏与板卡之间的数据线连接，并由Qt识别为多点触屏。"
                       "只有HDMI画面或只能模拟单鼠标的触屏不能同时移动、瞄准和攻击。"),
        page);
    help->setWordWrap(true);
    form->addRow(help);
    auto *quit = new QPushButton(QStringLiteral("退出游戏"), page);
    quit->setObjectName("quitTouchGame");
    connect(quit, &QPushButton::clicked, qApp, &QCoreApplication::quit);
    form->addRow(quit);
    return page;
}
} // namespace fps
