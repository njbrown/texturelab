#include "scenepanel.h"

#include "themedicon.h"
#include "undo/documentcommands.h"

#include <QComboBox>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QInputDialog>
#include <QKeyEvent>
#include <QMenu>
#include <QToolButton>
#include <QTreeWidget>
#include <QUndoStack>
#include <QVBoxLayout>

namespace {

enum Role { KindRole = Qt::UserRole, IdRole };
const int kSection = -1;

QString backgroundLabel(ViewSettings::Background b)
{
    switch (b) {
    case ViewSettings::Background::Hdri:
        return "sharp";
    case ViewSettings::Background::Blurred:
        return "blurred";
    case ViewSettings::Background::Color:
        return "colour background";
    case ViewSettings::Background::Gradient:
        return "gradient background";
    case ViewSettings::Background::Transparent:
        return "transparent background";
    }
    return QString();
}

QString tonemapperLabel(ViewSettings::Tonemapper t)
{
    switch (t) {
    case ViewSettings::Tonemapper::Aces:
        return "ACES";
    case ViewSettings::Tonemapper::Neutral:
        return "Neutral";
    case ViewSettings::Tonemapper::None:
        return "No tonemapping";
    }
    return QString();
}

} // namespace

ScenePanel::ScenePanel(QWidget* parent) : QWidget(parent)
{
    auto* layout = new QVBoxLayout(this);
    layout->setContentsMargins(4, 4, 4, 4);
    layout->setSpacing(4);

    auto* row = new QHBoxLayout();
    row->setSpacing(2);
    picker = new QComboBox(this);
    picker->setToolTip("The scene the 3D view shows");
    row->addWidget(picker, 1);

    sceneMenuButton = new QToolButton(this);
    sceneMenuButton->setText("Scene");
    sceneMenuButton->setToolTip("New, duplicate, rename or delete scenes");
    sceneMenuButton->setPopupMode(QToolButton::InstantPopup);
    auto* sceneMenu = new QMenu(sceneMenuButton);
    auto* newMenu = sceneMenu->addMenu("New Scene");
    newMenu->addAction("Default Studio", this, [this]() {
        addScene(PresentationScene::defaultStudio(), "Studio");
    });
    newMenu->addAction("Plain (like the Graph view)", this, [this]() {
        PresentationScene plain = PresentationScene::preview();
        plain.implicit = false;
        addScene(plain, "Scene");
    });
    sceneMenu->addAction("Duplicate Scene", this, [this]() {
        if (document && document->activeScene) {
            PresentationScene copy = *document->activeScene;
            copy.implicit = false;
            addScene(copy, document->activeScene->name + " Copy");
        }
    });
    sceneMenu->addAction("Rename Scene...", this, &ScenePanel::renameScene);
    auto* deleteAction = sceneMenu->addAction("Delete Scene", this, [this]() {
        if (document && document->activeScene && document->scenes.size() > 1)
            stack->push(new RemoveSceneCommand(document, document->activeScene));
    });
    connect(sceneMenu, &QMenu::aboutToShow, this, [this, deleteAction]() {
        deleteAction->setEnabled(document && document->scenes.size() > 1);
    });
    sceneMenuButton->setMenu(sceneMenu);
    row->addWidget(sceneMenuButton);

    addButton = new QToolButton(this);
    addButton->setIcon(themedToolIcon(":/icons/plus.svg"));
    addButton->setToolTip("Add a light or a shadow catcher floor");
    addButton->setPopupMode(QToolButton::InstantPopup);
    auto* addMenu = new QMenu(addButton);
    addMenu->addAction("Directional Light", this,
                       [this]() { addLight(SceneLight::Type::Directional); });
    addMenu->addAction("Spot Light", this, [this]() { addLight(SceneLight::Type::Spot); });
    addMenu->addAction("Point Light", this, [this]() { addLight(SceneLight::Type::Point); });
    addMenu->addSeparator();
    auto* floorAction = addMenu->addAction("Shadow Catcher Floor", this, &ScenePanel::addFloor);
    connect(addMenu, &QMenu::aboutToShow, this, [this, addMenu, floorAction]() {
        const bool scene = document && document->activeScene;
        floorAction->setEnabled(scene && !document->activeScene->hasFloor);
        const bool room =
            scene && document->activeScene->lights.size() < PresentationScene::MaxLights;
        for (auto* action : addMenu->actions())
            if (action != floorAction && !action->isSeparator())
                action->setEnabled(room);
    });
    addButton->setMenu(addMenu);
    row->addWidget(addButton);
    layout->addLayout(row);

    tree = new QTreeWidget(this);
    tree->setHeaderHidden(true);
    tree->setRootIsDecorated(true);
    tree->setContextMenuPolicy(Qt::CustomContextMenu);
    tree->installEventFilter(this);
    layout->addWidget(tree, 1);

    connect(picker, &QComboBox::activated, this, [this](int index) {
        if (document)
            document->setActiveScene(document->scenes.value(index));
    });
    connect(tree, &QTreeWidget::itemSelectionChanged, this, &ScenePanel::emitSelection);
    connect(tree, &QTreeWidget::itemChanged, this, &ScenePanel::onItemChanged);
    connect(tree, &QTreeWidget::customContextMenuRequested, this, &ScenePanel::showContextMenu);
}

void ScenePanel::setDocument(const TextureDocumentPtr& doc, QUndoStack* documentStack)
{
    if (document)
        document->disconnect(this);
    document = doc;
    stack = documentStack;
    if (document) {
        connect(document.data(), &TextureDocument::scenesChanged, this, &ScenePanel::refresh);
        connect(document.data(), &TextureDocument::activeSceneChanged, this, [this]() {
            refresh();
            emitSelection();
        });
        connect(document.data(), &TextureDocument::sceneChanged, this, &ScenePanel::refresh);
        connect(document.data(), &TextureDocument::texturesChanged, this, &ScenePanel::refresh);
        connect(document.data(), &TextureDocument::textureRenamed, this, &ScenePanel::refresh);
    }
    refresh();
}

void ScenePanel::refresh()
{
    rebuilding = true;
    QString selectedKey;
    if (auto* item = tree->currentItem())
        selectedKey = item->data(0, KindRole).toString() + ":" + item->data(0, IdRole).toString();

    picker->clear();
    tree->clear();
    if (!document || !document->activeScene) {
        rebuilding = false;
        return;
    }
    for (const auto& scene : document->scenes)
        picker->addItem(scene->implicit ? scene->name + " (not saved until edited)"
                                        : scene->name);
    picker->setCurrentIndex(document->scenes.indexOf(document->activeScene));

    const PresentationScene& s = *document->activeScene;
    QTreeWidgetItem* toSelect = nullptr;
    auto add = [&](QTreeWidgetItem* parent, const QString& text, int kind, const QString& id) {
        auto* item = parent ? new QTreeWidgetItem(parent, {text}) : new QTreeWidgetItem(tree, {text});
        item->setData(0, KindRole, kind);
        item->setData(0, IdRole, id);
        if (kind == kSection) {
            item->setFlags(Qt::ItemIsEnabled);
            QFont f = item->font(0);
            f.setBold(true);
            item->setFont(0, f);
        }
        if (selectedKey == QString("%1:%2").arg(kind).arg(id))
            toSelect = item;
        return item;
    };

    add(nullptr, QString("Camera — %1° field of view").arg(qRound(s.camera.fov)),
        int(SceneItemKind::Camera), QString());
    const auto* env = PresentationScene::findEnvironment(s.environment);
    add(nullptr,
        QString("Environment — %1 (%2)")
            .arg(env ? env->displayName : s.environment, backgroundLabel(s.view.background)),
        int(SceneItemKind::Environment), QString());
    add(nullptr,
        QString("Post — %1, exposure %2%3")
            .arg(tonemapperLabel(s.view.tonemapper), s.view.exposure >= 0 ? "+" : "")
            .arg(s.view.exposure, 0, 'f', 1),
        int(SceneItemKind::Post), QString());

    auto* lights = add(nullptr, "Lights", kSection, "lights");
    if (s.lights.isEmpty()) {
        auto* none = new QTreeWidgetItem(lights, {"None: lit by the environment"});
        none->setFlags(Qt::ItemIsEnabled);
        none->setForeground(0, palette().color(QPalette::Disabled, QPalette::Text));
        none->setData(0, KindRole, kSection);
    }
    for (const auto& light : s.lights) {
        const QString type = light.type == SceneLight::Type::Point  ? "point"
                             : light.type == SceneLight::Type::Spot ? "spot"
                                                                    : "directional";
        auto* item = add(lights,
                         QString("%1 — %2%3")
                             .arg(light.name, type,
                                  light.castsShadow() ? QString(", shadows") : QString()),
                         int(SceneItemKind::Light), light.id);
        item->setFlags(item->flags() | Qt::ItemIsUserCheckable);
        item->setCheckState(0, light.visible ? Qt::Checked : Qt::Unchecked);
        item->setToolTip(0, "Tick to turn it on or off. Delete removes it.");
    }
    lights->setExpanded(true);

    auto* objects = add(nullptr, "Objects", kSection, "objects");
    const auto texture = document->textureById(s.texture);
    const auto* mesh = PresentationScene::findMesh(s.mesh);
    auto* object = add(objects,
                       QString("%1 (%2) → %3")
                           .arg(s.objectName, mesh ? mesh->displayName : s.mesh,
                                texture ? texture->name : QString("the texture being edited")),
                       int(SceneItemKind::Object), s.objectId);
    object->setFlags(object->flags() | Qt::ItemIsUserCheckable);
    object->setCheckState(0, s.objectVisible ? Qt::Checked : Qt::Unchecked);
    if (s.hasFloor) {
        auto* floor = add(objects, QString("%1 — shadow catcher").arg(s.floor.name),
                          int(SceneItemKind::Floor), s.floor.id);
        floor->setFlags(floor->flags() | Qt::ItemIsUserCheckable);
        floor->setCheckState(0, s.floor.visible ? Qt::Checked : Qt::Unchecked);
        floor->setToolTip(0, "Tick to show or hide it. Delete removes it.");
    }
    objects->setExpanded(true);

    if (toSelect) {
        tree->setCurrentItem(toSelect);
        toSelect->setSelected(true);
    }
    rebuilding = false;
}

void ScenePanel::select(SceneItemKind kind, const QString& id)
{
    for (QTreeWidgetItemIterator it(tree); *it; ++it) {
        if ((*it)->data(0, KindRole).toInt() == int(kind) &&
            (id.isEmpty() || (*it)->data(0, IdRole).toString() == id)) {
            tree->setCurrentItem(*it);
            return;
        }
    }
}

void ScenePanel::emitSelection()
{
    if (rebuilding)
        return;
    auto* item = tree->currentItem();
    if (!item || !item->isSelected())
        return;
    const int kind = item->data(0, KindRole).toInt();
    if (kind == kSection)
        return;
    emit itemSelected(SceneItemKind(kind), item->data(0, IdRole).toString());
}

void ScenePanel::edit(const QString& text, const std::function<void(PresentationScene&)>& change)
{
    if (!document || !document->activeScene || !stack)
        return;
    const auto scene = document->activeScene;
    PresentationScene after = *scene;
    change(after);
    if (after != *scene)
        stack->push(new SceneEditCommand(document, scene, *scene, after, text));
}

void ScenePanel::addScene(const PresentationScene& from, const QString& name)
{
    if (!document || !stack)
        return;
    auto scene = ScenePtr::create(from);
    scene->id = document->newSceneId();
    scene->name = document->uniqueSceneName(name);
    scene->implicit = false;
    stack->push(new AddSceneCommand(document, scene,
                                    document->scenes.indexOf(document->activeScene) + 1,
                                    "New Scene"));
}

void ScenePanel::ensurePresentationScene()
{
    if (!document)
        return;
    const bool onlyPreview = document->scenes.size() == 1 && document->scenes.first()->implicit;
    if (onlyPreview)
        addScene(PresentationScene::defaultStudio(), "Studio");
}

void ScenePanel::addLight(SceneLight::Type type)
{
    if (!document || !document->activeScene)
        return;
    const auto& lights = document->activeScene->lights;
    if (lights.size() >= PresentationScene::MaxLights)
        return; // the spec's limit (§C3)
    SceneLight light;
    int n = 1;
    auto taken = [&](const QString& id) {
        return std::any_of(lights.begin(), lights.end(),
                           [&](const SceneLight& l) { return l.id == id; });
    };
    while (taken(QString("l%1").arg(n)))
        ++n;
    light.id = QString("l%1").arg(n);
    light.type = type;
    if (type == SceneLight::Type::Point) {
        light.name = "Point Light";
        light.position = {2, 2, -2};
        light.intensity = 15.0f;
    }
    else if (type == SceneLight::Type::Spot) {
        light.name = "Spot Light";
        light.position = {-3, 5, -3};
        light.target = {0, 0, 0};
        light.intensity = 60.0f;
        // Spots are for shaping light: shadows on, if there's room.
        light.shadow.enabled =
            document->activeScene->shadowCasterCount() < PresentationScene::MaxShadowCasters;
        light.shadow.resolution = 1024;
    }
    else {
        light.name = "Light";
        light.setAngles(-30, 45);
        light.intensity = 1.5f;
    }
    edit("Add Light", [&](PresentationScene& s) { s.lights.append(light); });
    select(SceneItemKind::Light, light.id);
}

void ScenePanel::deleteSelectedLight()
{
    auto* item = tree->currentItem();
    if (!item || item->data(0, KindRole).toInt() != int(SceneItemKind::Light))
        return;
    const QString id = item->data(0, IdRole).toString();
    edit("Delete Light", [&](PresentationScene& s) {
        s.lights.erase(std::remove_if(s.lights.begin(), s.lights.end(),
                                      [&](const SceneLight& l) { return l.id == id; }),
                       s.lights.end());
    });
    select(SceneItemKind::Environment);
}

void ScenePanel::addFloor()
{
    if (!document || !document->activeScene || document->activeScene->hasFloor)
        return;
    edit("Add Shadow Catcher", [](PresentationScene& s) {
        s.hasFloor = true;
        s.floor = SceneFloor();
    });
    select(SceneItemKind::Floor);
}

void ScenePanel::deleteSelected()
{
    auto* item = tree->currentItem();
    if (!item)
        return;
    if (item->data(0, KindRole).toInt() == int(SceneItemKind::Floor)) {
        edit("Delete Shadow Catcher", [](PresentationScene& s) { s.hasFloor = false; });
        select(SceneItemKind::Object);
        return;
    }
    deleteSelectedLight();
}

void ScenePanel::renameScene()
{
    if (!document || !document->activeScene)
        return;
    bool ok = false;
    const QString name = QInputDialog::getText(this, "Rename Scene", "Name:", QLineEdit::Normal,
                                               document->activeScene->name, &ok);
    if (!ok || name.trimmed().isEmpty())
        return;
    const QString unique = document->uniqueSceneName(name, document->activeScene);
    edit("Rename Scene", [&](PresentationScene& s) { s.name = unique; });
}

void ScenePanel::onItemChanged(QTreeWidgetItem* item)
{
    if (rebuilding || !document || !document->activeScene)
        return;
    const int kind = item->data(0, KindRole).toInt();
    const bool on = item->checkState(0) == Qt::Checked;
    const QString id = item->data(0, IdRole).toString();
    if (kind == int(SceneItemKind::Light)) {
        edit(on ? "Show Light" : "Hide Light", [&](PresentationScene& s) {
            for (auto& l : s.lights)
                if (l.id == id)
                    l.visible = on;
        });
    }
    else if (kind == int(SceneItemKind::Object)) {
        edit(on ? "Show Object" : "Hide Object",
             [&](PresentationScene& s) { s.objectVisible = on; });
    }
    else if (kind == int(SceneItemKind::Floor)) {
        edit(on ? "Show Shadow Catcher" : "Hide Shadow Catcher",
             [&](PresentationScene& s) { s.floor.visible = on; });
    }
}

void ScenePanel::showContextMenu(const QPoint& pos)
{
    auto* item = tree->itemAt(pos);
    QMenu menu(this);
    if (item && item->data(0, KindRole).toInt() == int(SceneItemKind::Light)) {
        tree->setCurrentItem(item);
        const QString id = item->data(0, IdRole).toString();
        menu.addAction("Duplicate Light", this, [this, id]() {
            const auto& lights = document->activeScene->lights;
            for (const auto& l : lights)
                if (l.id == id) {
                    SceneLight copy = l;
                    int n = 1;
                    auto taken = [&](const QString& c) {
                        return std::any_of(lights.begin(), lights.end(),
                                           [&](const SceneLight& x) { return x.id == c; });
                    };
                    while (taken(QString("l%1").arg(n)))
                        ++n;
                    copy.id = QString("l%1").arg(n);
                    copy.name = l.name + " Copy";
                    if (lights.size() < PresentationScene::MaxLights)
                        edit("Duplicate Light",
                             [&](PresentationScene& s) { s.lights.append(copy); });
                    select(SceneItemKind::Light, copy.id);
                    break;
                }
        });
        menu.addAction("Delete Light", this, &ScenePanel::deleteSelectedLight);
    }
    else if (item && item->data(0, KindRole).toInt() == int(SceneItemKind::Floor)) {
        tree->setCurrentItem(item);
        menu.addAction("Delete Shadow Catcher", this, &ScenePanel::deleteSelected);
    }
    else {
        const bool room = document && document->activeScene &&
                          document->activeScene->lights.size() < PresentationScene::MaxLights;
        menu.addAction("Add Directional Light", this,
                       [this]() { addLight(SceneLight::Type::Directional); })
            ->setEnabled(room);
        menu.addAction("Add Spot Light", this, [this]() { addLight(SceneLight::Type::Spot); })
            ->setEnabled(room);
        menu.addAction("Add Point Light", this,
                       [this]() { addLight(SceneLight::Type::Point); })
            ->setEnabled(room);
        if (document && document->activeScene && !document->activeScene->hasFloor)
            menu.addAction("Add Shadow Catcher Floor", this, &ScenePanel::addFloor);
    }
    menu.exec(tree->viewport()->mapToGlobal(pos));
}

bool ScenePanel::eventFilter(QObject* watched, QEvent* event)
{
    if (watched == tree && event->type() == QEvent::KeyPress) {
        auto* key = static_cast<QKeyEvent*>(event);
        if (key->key() == Qt::Key_Delete || key->key() == Qt::Key_Backspace) {
            deleteSelected();
            return true;
        }
    }
    return QWidget::eventFilter(watched, event);
}
