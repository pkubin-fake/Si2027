#include "gamewidget.h"
#include <QComboBox>
#include <QDialog>
#include <QDir>
#include <QFileDialog>
#include <QLabel>
#include <QLineEdit>
#include <QPushButton>
#include <QSettings>
#include <QVBoxLayout>

namespace fps {
void GameWidget::refreshCharacterLibrary() {
    const auto roots = appSettings().value("character/libraryRoots").toStringList();
    auto scan = roots;
    if (!m_characterPath.isEmpty())
        scan.prepend(QDir::cleanPath(QDir(m_characterPath).absoluteFilePath("..")));
    scan.removeDuplicates();
    m_characterPaths = visual::characterLibrary(scan);
    if (m_character.ready())
        m_characterPaths[m_character.asset().assetId] = m_characterPath;
    m_missingCharacters.clear();
    for (auto &[id, renderer] : m_remoteCharacters) {
        (void)id;
        renderer->destroy();
    }
    m_remoteCharacters.clear();
}
bool GameWidget::selectCharacterDirectory(const QString &directory) {
    if (!m_ready || directory.trimmed().isEmpty())
        return false;
    release();
    const auto path = QDir(directory).absolutePath();
    makeCurrent();
    const bool loaded = m_character.initialize(path);
    if (loaded) {
        m_characterPath = path;
        auto settings = appSettings();
        settings.setValue("character/basic", false);
        settings.setValue("character/directory", path);
        auto roots = settings.value("character/libraryRoots").toStringList();
        roots.prepend(QDir::cleanPath(QDir(path).absoluteFilePath("..")));
        roots.removeDuplicates();
        settings.setValue("character/libraryRoots", roots.mid(0, 8));
        refreshCharacterLibrary();
        m_session.setAppearance(m_character.asset().assetId);
    }
    doneCurrent();
    update();
    return loaded;
}
void GameWidget::useBasicCharacter() {
    if (!m_ready)
        return;
    release();
    makeCurrent();
    m_character.useBasic();
    m_characterPath.clear();
    refreshCharacterLibrary();
    doneCurrent();
    appSettings().setValue("character/basic", true);
    m_session.setAppearance({});
    update();
}
visual::CharacterRenderer *GameWidget::remoteCharacter(const QString &id) {
    if (id.isEmpty())
        return nullptr;
    if (m_character.ready() && m_character.asset().assetId == id)
        return &m_character;
    if (const auto found = m_remoteCharacters.find(id); found != m_remoteCharacters.end())
        return found->second.get();
    const auto path = m_characterPaths.find(id);
    if (path == m_characterPaths.end() || m_missingCharacters.contains(id))
        return nullptr;
    auto renderer = std::make_unique<visual::CharacterRenderer>();
    const bool loaded = renderer->initialize(path->second);
    // A manifest is only an index. Verify the actual bytes before using a peer's identity.
    if (!loaded || renderer->asset().assetId != id) {
        renderer->destroy();
        m_missingCharacters.insert(id);
        m_vao.bind();
        m_program.bind();
        return nullptr;
    }
    auto *result = renderer.get();
    m_remoteCharacters.emplace(id, std::move(renderer));
    m_vao.bind();
    m_program.bind();
    return result;
}
QWidget *GameWidget::characterSettings(QDialog &dialog, bool &showCharacter) {
    auto *page = new QWidget(&dialog);
    auto *layout = new QVBoxLayout(page);
    auto *status = new QLabel(page);
    status->setObjectName("characterStatus");
    status->setWordWrap(true);
    status->setTextInteractionFlags(Qt::TextSelectableByMouse);
    auto *path = new QLineEdit(page);
    path->setObjectName("characterDirectory");
    path->setReadOnly(true);
    auto refresh = [this, status, path] {
        const QString author = m_character.ready() ? m_character.asset().author : QString{};
        status->setText(m_character.status() +
                        (author.isEmpty() ? QString{} : QStringLiteral("\n作者 / 权利人：") + author) +
                        QStringLiteral("\n本机已发现 %1 "
                                       "个角色包。外观不改变碰撞盒和伤害。\n切换仅影响自己的角色；其他玩家按"
                                       "各自角色标识显示，无本地资源时使用基础人物。")
                            .arg(m_characterPaths.size()));
        if (m_character.ready()) {
            const auto pose = m_character.asset().poses.find("fp_creed");
            if (pose == m_character.asset().poses.end() || !pose->second.rig.enabled)
                status->setText(status->text() +
                                QStringLiteral("\n当前角色包不含新版挥刀手臂蒙皮；请重新选择 "
                                               "characters_v019 中的具体角色文件夹。"));
        }
        path->setText(m_characterPath);
    };
    refresh();
    layout->addWidget(status);
    layout->addWidget(new QLabel(QStringLiteral("当前角色文件夹"), page));
    layout->addWidget(path);
    auto *browse = new QPushButton(QStringLiteral("浏览文件夹，选择角色…"), page);
    browse->setObjectName("browseCharacterDirectory");
    browse->setEnabled(m_ready);
    connect(browse, &QPushButton::clicked, &dialog, [this, &dialog, refresh] {
        const auto folder = QFileDialog::getExistingDirectory(
            &dialog, QStringLiteral("选择包含 character.glb 和 character.json 的角色文件夹"),
            m_characterPath.isEmpty() ? QDir::homePath() : m_characterPath,
            QFileDialog::ShowDirsOnly | QFileDialog::DontResolveSymlinks);
        if (!folder.isEmpty()) {
            selectCharacterDirectory(folder);
            refresh();
        }
    });
    layout->addWidget(browse);
    auto *basic = new QPushButton(QStringLiteral("使用基础人物（不加载外部模型）"), page);
    basic->setObjectName("useBasicCharacter");
    basic->setEnabled(m_ready);
    connect(basic, &QPushButton::clicked, &dialog, [this, refresh] {
        useBasicCharacter();
        refresh();
    });
    layout->addWidget(basic);
    auto *rescan = new QPushButton(QStringLiteral("重新扫描已添加的本地资源库"), page);
    rescan->setObjectName("rescanCharacterLibrary");
    rescan->setEnabled(m_ready);
    connect(rescan, &QPushButton::clicked, &dialog, [this, refresh] {
        makeCurrent();
        refreshCharacterLibrary();
        doneCurrent();
        refresh();
    });
    layout->addWidget(rescan);
    auto *help = new QLabel(
        QStringLiteral("选择转换后的角色文件夹，不是原 PMX / BLEND 所在文件夹。\n"
                       "每包包含 character.glb、character.json 与原使用说明；PNG 贴图已嵌入 GLB。"
                       "\n选择会立即生效并记住路径，下次启动仍使用它；取消选择不改变原角色。"
                       "\n同一资源库下的角色文件夹会一并索引，只在有玩家使用时加载。服务器只同步 SHA256 "
                       "标识，不传本地路径或模型。"
                       "\nF2 查看完整角色：WASD 预览腿部跑步，空格预览跳跃，鼠标拖动旋转。"
                       "协调持枪需要格式 3 的新角色包；格式 2 保留旧腿部动画，格式 1 为静态。"
                       "\n模型仅本地使用，不进入分享包；请遵守每个包自己的使用规则。"),
        page);
    help->setWordWrap(true);
    layout->addWidget(help);
    layout->addWidget(new QLabel(QStringLiteral("展示动作（仅预览，不移动或操控服务器角色）"), page));
    auto *motion = new QComboBox(page);
    motion->setObjectName("characterPreviewMotion");
    motion->addItems({QStringLiteral("站立"), QStringLiteral("向前跑"), QStringLiteral("向后跑"),
                      QStringLiteral("向左螃蟹步"), QStringLiteral("向右螃蟹步"), QStringLiteral("左前跑"),
                      QStringLiteral("右前跑"), QStringLiteral("左后跑"), QStringLiteral("右后跑")});
    motion->setCurrentIndex(m_previewMotion);
    connect(motion, qOverload<int>(&QComboBox::currentIndexChanged), this,
            &GameWidget::setCharacterPreviewMotion);
    layout->addWidget(motion);
    auto *preview = new QPushButton(QStringLiteral("查看完整角色 / F2"), page);
    preview->setObjectName("characterPreview");
    connect(preview, &QPushButton::clicked, &dialog, [&dialog, &showCharacter] {
        showCharacter = true;
        dialog.accept();
    });
    layout->addWidget(preview);
    layout->addStretch();
    return page;
}
} // namespace fps
