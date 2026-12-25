#include "gamewidget.h"
#include <QDialog>
#include <QDir>
#include <QFileDialog>
#include <QLabel>
#include <QLineEdit>
#include <QPushButton>
#include <QSettings>
#include <QVBoxLayout>

namespace fps {
void GameWidget::drawWeapon(WeaponKind kind, const QMatrix4x4 &model, bool hands, float reloadProgress,
                            float recoil) {
    if (kind != WeaponKind::Rifle || !m_rifle.ready()) {
        draw(QStringLiteral("%1weapon_%2").arg(hands ? "" : "bare_").arg(int(kind)), model);
        return;
    }
    for (const auto &part : m_rifle.parts)
        draw("rifle_" + part.name, model * visual::weaponPartPose(part.name, reloadProgress, recoil));
    if (hands)
        draw("rifle_hands", model);
}
bool GameWidget::selectRifleDirectory(const QString &directory) {
    if (!m_ready || directory.trimmed().isEmpty())
        return false;
    visual::WeaponAsset candidate;
    if (!candidate.load(directory)) {
        m_rifleStatus = QStringLiteral("选择失败，保留当前外观：") + candidate.error;
        return false;
    }
    release();
    makeCurrent();
    m_rifle = std::move(candidate);
    m_riflePath = QDir(directory).absolutePath();
    m_rifleStatus.clear();
    rebuild();
    doneCurrent();
    appSettings().setValue("weapon/rifleDirectory", m_riflePath);
    appSettings().setValue("weapon/basic", false);
    update();
    return true;
}
void GameWidget::useBasicRifle() {
    if (!m_ready)
        return;
    release();
    makeCurrent();
    m_rifle = {};
    m_riflePath.clear();
    m_rifleStatus.clear();
    rebuild();
    doneCurrent();
    appSettings().remove("weapon/rifleDirectory");
    appSettings().setValue("weapon/basic", true);
    update();
}
QWidget *GameWidget::weaponSettings(QDialog &dialog) {
    auto *page = new QWidget(&dialog);
    auto *layout = new QVBoxLayout(page);
    auto *status = new QLabel(page);
    status->setObjectName("rifleModelStatus");
    status->setWordWrap(true);
    auto *path = new QLineEdit(page);
    path->setObjectName("rifleDirectory");
    path->setReadOnly(true);
    auto refresh = [this, status, path] {
        status->setText((m_rifle.ready() ? m_rifle.name + QStringLiteral(" · 本机私有模型")
                                         : QStringLiteral("基础程序化步枪")) +
                        "\n" + m_rifleStatus);
        path->setText(m_riflePath);
    };
    refresh();
    layout->addWidget(status);
    layout->addWidget(path);
    auto *browse = new QPushButton(QStringLiteral("浏览文件夹，选择步枪模型…"), page);
    browse->setObjectName("browseRifleDirectory");
    browse->setEnabled(m_ready);
    connect(browse, &QPushButton::clicked, &dialog, [this, &dialog, refresh] {
        const auto dir = QFileDialog::getExistingDirectory(
            &dialog, QStringLiteral("选择含 weapon.json 与 weapon.mesh 的转换后目录"),
            m_riflePath.isEmpty() ? QDir::homePath() : m_riflePath,
            QFileDialog::ShowDirsOnly | QFileDialog::DontResolveSymlinks);
        if (!dir.isEmpty()) {
            selectRifleDirectory(dir);
            refresh();
        }
    });
    layout->addWidget(browse);
    auto *basic = new QPushButton(QStringLiteral("恢复基础步枪"), page);
    basic->setObjectName("useBasicRifle");
    connect(basic, &QPushButton::clicked, &dialog, [this, refresh] {
        useBasicRifle();
        refresh();
    });
    layout->addWidget(basic);
    auto *help = new QLabel(
        QStringLiteral(
            "1狙击枪、2冲锋枪、3信条、4手枪、5步枪。冲锋枪左手抓新增前握把，手枪改为单手。\n"
            "本机有 Honey Badger 转换资源时默认恢复你的步枪；不再需要手动重新选一次。\n"
            "下面仅选择私有步枪转换目录，不是原始 FBX。立即生效并记住路径，取消不改变外观。\n"
            "本轮支持 AAC Honey Badger 的材质颜色、枪体、弹匣和枪机；没有图片贴图。"
            "不额外拼接旧式镜筒，保留1.5倍瞄准辅助并显示抬枪动作。换弹时弹匣抽出/插入，射击时枪机短行程运动；"
            "不是完整手指换弹或原FBX动画播放。\n"
            "这是本机步枪外观，自己、对手和稻草人的步枪均按本机资源绘制；"
            "不改变服务器伤害、弹速、弹量，不向服务器或其他玩家发送模型。\n"
            "没有资源的玩家仍能联机，显示基础步枪。授权未确认，资源不能放进分享包。"),
        page);
    help->setWordWrap(true);
    layout->addWidget(help);
    layout->addStretch();
    return page;
}
} // namespace fps
