#include "gamewidget.h"
#include <QComboBox>
#include <QFormLayout>
#include <QGroupBox>
#include <QLabel>
#include <QPushButton>
#include <QScrollArea>
#include <QVBoxLayout>

namespace fps {
QWidget *GameWidget::skillSettings(QWidget *parent) {
    auto *page = new QWidget(parent);
    page->setObjectName("skillPage");
    auto *layout = new QVBoxLayout(page);
    auto *balance = new QLabel(page);
    balance->setObjectName("skillBalance");
    layout->addWidget(balance);
    const bool allFree = std::all_of(m_session.skills().begin(), m_session.skills().end(),
                                     [](const auto &s) { return s.price == 0; });
    auto *hint = new QLabel(
        QStringLiteral(
            "每位新加入的玩家有 10 金币。%1购买后归本次连接所有，"
            "换槽不重复收费。V/G 可留空，也可选同一种技能（共享冷却）。\n"
            "V/G 先拿在手上并显示轨迹。烟雾左键投出；手雷按住左键拉环，松开投出，按下起 3 秒爆炸。")
            .arg(allFree ? QStringLiteral("当前目录所有技能免费；")
                         : QStringLiteral("价格以服务器目录为准；")),
        page);
    hint->setWordWrap(true);
    layout->addWidget(hint);
    auto *form = new QFormLayout;
    std::array<QComboBox *, SkillSlotCount> selectors{};
    for (std::size_t i = 0; i < SkillSlotCount; ++i) {
        auto *combo = new QComboBox(page);
        combo->setObjectName(QStringLiteral("skillSlot%1").arg(QChar(SkillKeys[i])));
        combo->addItem(QStringLiteral("不配置技能"), QString{});
        for (const auto &s : m_session.skills()) {
            combo->addItem(QStringLiteral("%1 · %2 金币 · 冷却 %3 秒")
                               .arg(QString::fromStdString(s.name))
                               .arg(s.price)
                               .arg(s.cooldown, 0, 'f', 1),
                           QString::fromStdString(s.id));
            combo->setItemData(combo->count() - 1, QString::fromStdString(s.description), Qt::ToolTipRole);
        }
        const auto *p = m_session.local();
        if (p)
            combo->setCurrentIndex(std::max(0, combo->findData(QString::fromStdString(p->skills[i]))));
        selectors[i] = combo;
        form->addRow(QStringLiteral("%1 键技能").arg(QChar(SkillKeys[i])), combo);
    }
    layout->addLayout(form);
    auto *cost = new QLabel(page);
    cost->setObjectName("skillCost");
    layout->addWidget(cost);
    auto *apply = new QPushButton(QStringLiteral("应用配置（服务器确认）"), page);
    apply->setObjectName("applySkills");
    layout->addWidget(apply);
    auto *status = new QLabel(page);
    status->setWordWrap(true);
    status->setObjectName("skillStatus");
    layout->addWidget(status);
    auto refresh = [this, selectors, balance, cost, apply, status] {
        const auto *p = m_session.local();
        balance->setText(p ? QStringLiteral("你的金币：%1 / 初始 10　·　仅修改自己的技能").arg(p->coins)
                           : QStringLiteral("尚未连接：请先在“连接与设置”中进入服务器。"));
        std::set<std::string> purchases;
        int total = 0;
        for (auto *combo : selectors) {
            combo->setEnabled(m_session.online() && p);
            const auto id = combo->currentData().toString().toStdString();
            const auto *s = findSkill(m_session.skills(), id);
            if (s && p && !p->ownedSkills.count(id) && purchases.insert(id).second)
                total += s->price;
        }
        cost->setText(QStringLiteral("本次需要：%1 金币%2")
                          .arg(total)
                          .arg(p && total > p->coins ? QStringLiteral("（余额不足）") : QString{}));
        apply->setEnabled(m_session.online() && p && total <= p->coins);
        status->setText(m_session.loadoutStatus());
    };
    for (auto *combo : selectors)
        connect(combo, qOverload<int>(&QComboBox::currentIndexChanged), page, [refresh](int) { refresh(); });
    connect(apply, &QPushButton::clicked, page, [this, selectors, refresh] {
        SkillLoadout selection;
        for (std::size_t i = 0; i < SkillSlotCount; ++i)
            selection[i] = selectors[i]->currentData().toString().toStdString();
        m_session.configureSkills(selection);
        refresh();
    });
    auto *scroll = new QScrollArea(page);
    scroll->setWidgetResizable(true);
    auto *cards = new QWidget(scroll);
    auto *cardsLayout = new QVBoxLayout(cards);
    for (const auto &s : m_session.skills()) {
        auto *box = new QGroupBox(
            QStringLiteral("%1　·　%2 金币").arg(QString::fromStdString(s.name)).arg(s.price), cards);
        auto *row = new QVBoxLayout(box);
        auto *description = new QLabel(
            QString::fromStdString(s.description) +
                QStringLiteral("\n冷却 %1 秒　·　范围 %2 m　·　%3 %4 秒")
                    .arg(s.cooldown, 0, 'f', 1)
                    .arg(s.radius, 0, 'f', 1)
                    .arg(s.effect == SkillEffect::Smoke ? QStringLiteral("烟幕") : QStringLiteral("爆炸表现"))
                    .arg(s.duration, 0, 'f', 1),
            box);
        description->setWordWrap(true);
        row->addWidget(description);
        cardsLayout->addWidget(box);
    }
    cardsLayout->addStretch();
    scroll->setWidget(cards);
    layout->addWidget(scroll, 1);
    auto *timer = new QTimer(page);
    connect(timer, &QTimer::timeout, page, refresh);
    timer->start(150);
    refresh();
    return page;
}
} // namespace fps
