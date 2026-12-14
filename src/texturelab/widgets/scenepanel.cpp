#include "scenepanel.h"

#include "package/assetstore.h"
#include "themedicon.h"
#include "undo/documentcommands.h"

#include <QComboBox>
#include <QFileInfo>
#include <QJsonObject>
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
    newMenu->addAction("Product on White", this, [this]() {
        addScene(PresentationScene::productOnWhite(), "Product");
    });
    newMenu->addAction("Dark Dramatic", this, [this]() {
        addScene(PresentationScene::darkDramatic(), "Dramatic");
    });
    newMenu->addAction("Outdoor Daylight", this, [this]() {
        addScene(PresentationScene::outdoorDaylight(), "Outdoor");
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
    addButton->setToolTip("Add a light, an object, a camera bookmark or a shadow catcher");
    addButton->setPopupMode(QToolButton::InstantPopup);
    auto* addMenu = new QMenu(addButton);
    // Rebuilt each time: the project's models change.
    connect(addMenu, &QMenu::aboutToShow, this, [this, addMenu]() {
        addMenu->clear();
        const bool scene = document && document->activeScene;
        const bool lightRoom =
            scene && document->activeScene->lights.size() < PresentationScene::MaxLights;
        const bool objectRoom =
            scene && document->activeScene->objects.size() < PresentationScene::MaxObjects;
        for (auto [label, type] : {std::pair{"Directional Light", SceneLight::Type::Directional},
                                   std::pair{"Spot Light", SceneLight::Type::Spot},
                                   std::pair{"Point Light", SceneLight::Type::Point}})
            addMenu->addAction(label, this, [this, type = type]() { addLight(type); })
                ->setEnabled(lightRoom);
        addMenu->addSeparator();
        auto* meshes = addMenu->addMenu("Object");
        meshes->setEnabled(objectRoom);
        for (const auto& mesh : PresentationScene::builtinMeshes())
            meshes->addAction(mesh.displayName, this,
                              [this, mesh]() { addObject(mesh.id, mesh.displayName); });
        auto* models = addMenu->addMenu("Model from the Project");
        if (document)
            for (const auto& id : document->assetIds())
                if (AssetStore::instance().info(id).kind == QLatin1String("model")) {
                    const QString name = document->assetName(id);
                    models->addAction(name, this, [this, id, name]() {
                        addObject(AssetStore::refForId(id), QFileInfo(name).completeBaseName());
                    });
                }
        models->setEnabled(objectRoom && !models->isEmpty());
        if (models->isEmpty())
            models->setToolTip("Import a .glb in the Project panel first");
        addMenu->addAction("Camera Bookmark", this, &ScenePanel::addCameraBookmark)
            ->setEnabled(scene);
        addMenu->addSeparator();
        addMenu->addAction("Shadow Catcher Floor", this, &ScenePanel::addFloor)
            ->setEnabled(scene && !document->activeScene->hasFloor);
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
    connect(tree, &QTreeWidget::itemDoubleClicked, this, [this](QTreeWidgetItem* item) {
        if (item && item->data(0, KindRole).toInt() == int(SceneItemKind::Camera))
            lookThrough(item->data(0, IdRole).toString());
    });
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

    auto* cameras = add(nullptr, "Cameras", kSection, "cameras");
    for (int i = 0; i < s.cameras.size(); ++i) {
        const SceneCamera& cam = s.cameras[i];
        QStringList notes{QString("%1°").arg(qRound(cam.fov))};
        if (cam.locked)
            notes << "locked";
        auto* item = add(cameras,
                         QString("%1%2 — %3")
                             .arg(i == s.activeCamera ? QString::fromUtf8("● ") : QString(),
                                  cam.name, notes.join(", ")),
                         int(SceneItemKind::Camera), cam.id);
        item->setToolTip(0, i == s.activeCamera
                                ? "The 3D view looks through this camera"
                                : "Double-click to look through it");
    }
    cameras->setExpanded(true);
    const auto* env = PresentationScene::findEnvironment(s.environment);
    add(nullptr,
        QString("Environment — %1 (%2)")
            .arg(env ? env->displayName
                     : document->assetName(AssetStore::idFromRef(s.environment)),
                 backgroundLabel(s.view.background)),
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
    for (const auto& o : s.objects) {
        const auto texture = document->textureById(o.texture);
        const auto* mesh = PresentationScene::findMesh(o.mesh);
        const QString meshName =
            mesh ? mesh->displayName
                 : document->assetName(AssetStore::idFromRef(o.mesh));
        auto* object = add(objects,
                           QString("%1 (%2) → %3")
                               .arg(o.name, meshName,
                                    texture ? texture->name : QString("the texture being edited")),
                           int(SceneItemKind::Object), o.id);
        object->setFlags(object->flags() | Qt::ItemIsUserCheckable);
        object->setCheckState(0, o.visible ? Qt::Checked : Qt::Unchecked);
        object->setToolTip(0, "Tick to show or hide it. Delete removes it.");
    }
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
    const int kind = item->data(0, KindRole).toInt();
    const QString id = item->data(0, IdRole).toString();
    if (kind == int(SceneItemKind::Floor)) {
        edit("Delete Shadow Catcher", [](PresentationScene& s) { s.hasFloor = false; });
        select(SceneItemKind::Object);
        return;
    }
    if (kind == int(SceneItemKind::Object)) {
        edit("Delete Object", [&](PresentationScene& s) {
            const int i = s.objectIndex(id);
            if (i >= 0)
                s.objects.removeAt(i);
        });
        select(SceneItemKind::Object);
        return;
    }
    if (kind == int(SceneItemKind::Camera)) {
        // One camera always stays.
        if (!document || !document->activeScene || document->activeScene->cameras.size() < 2)
            return;
        edit("Delete Camera", [&](PresentationScene& s) {
            const QString active = s.camera().id;
            for (int i = 0; i < s.cameras.size(); ++i)
                if (s.cameras[i].id == id) {
                    s.cameras.removeAt(i);
                    break;
                }
            s.activeCamera = 0;
            for (int i = 0; i < s.cameras.size(); ++i)
                if (s.cameras[i].id == active)
                    s.activeCamera = i;
        });
        select(SceneItemKind::Camera);
        return;
    }
    deleteSelectedLight();
}

void ScenePanel::addObject(const QString& mesh, const QString& name)
{
    if (!document || !document->activeScene ||
        document->activeScene->objects.size() >= PresentationScene::MaxObjects)
        return;
    const PresentationScene& scene = *document->activeScene;
    SceneObject object;
    object.id = scene.uniqueId("o");
    object.name = name;
    object.mesh = mesh;
    // Beside what's there already, on the same ground.
    if (!scene.objects.isEmpty()) {
        float right = -1e9f;
        for (const auto& o : scene.objects) {
            QVector3D min, max;
            o.localBounds(min, max);
            right = qMax(right, o.position.x() + max.x() * o.scale.x());
        }
        QVector3D min, max;
        object.localBounds(min, max);
        object.position.setX(right + 0.5f - min.x());
        if (scene.hasFloor && scene.floor.snapToObject)
            object.position.setY(scene.floorHeight() + 0.005f - (min.y() - object.heightScale));
    }
    edit("Add Object", [&](PresentationScene& s) { s.objects.append(object); });
    select(SceneItemKind::Object, object.id);
}

void ScenePanel::duplicateObject(const QString& id)
{
    if (!document || !document->activeScene)
        return;
    const PresentationScene& scene = *document->activeScene;
    const SceneObject* source = scene.object(id);
    if (!source || scene.objects.size() >= PresentationScene::MaxObjects)
        return;
    SceneObject copy = *source;
    copy.id = scene.uniqueId("o");
    copy.name = source->name + " Copy";
    QVector3D min, max;
    copy.localBounds(min, max);
    copy.position.setX(copy.position.x() + (max.x() - min.x()) * copy.scale.x() + 0.5f);
    edit("Duplicate Object", [&](PresentationScene& s) { s.objects.append(copy); });
    select(SceneItemKind::Object, copy.id);
}

void ScenePanel::addCameraBookmark()
{
    if (!document || !document->activeScene)
        return;
    const PresentationScene& scene = *document->activeScene;
    // The view as it is now, as a new camera to come back to.
    SceneCamera bookmark = scene.camera();
    bookmark.id = scene.uniqueId("c");
    bookmark.name = QString("Camera %1").arg(scene.cameras.size() + 1);
    bookmark.locked = false;
    bookmark.extra = QJsonObject();
    edit("Add Camera Bookmark", [&](PresentationScene& s) {
        s.cameras.append(bookmark);
        s.activeCamera = int(s.cameras.size()) - 1;
    });
    select(SceneItemKind::Camera, bookmark.id);
}

void ScenePanel::lookThrough(const QString& cameraId)
{
    edit("Switch Camera", [&](PresentationScene& s) {
        for (int i = 0; i < s.cameras.size(); ++i)
            if (s.cameras[i].id == cameraId)
                s.activeCamera = i;
    });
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
        edit(on ? "Show Object" : "Hide Object", [&](PresentationScene& s) {
            if (SceneObject* o = s.object(id))
                o->visible = on;
        });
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
    else if (item && item->data(0, KindRole).toInt() == int(SceneItemKind::Object)) {
        tree->setCurrentItem(item);
        const QString id = item->data(0, IdRole).toString();
        const bool room = document->activeScene->objects.size() < PresentationScene::MaxObjects;
        menu.addAction("Duplicate Object", this, [this, id]() { duplicateObject(id); })
            ->setEnabled(room);
        menu.addAction("Delete Object", this, &ScenePanel::deleteSelected);
    }
    else if (item && item->data(0, KindRole).toInt() == int(SceneItemKind::Camera)) {
        tree->setCurrentItem(item);
        const QString id = item->data(0, IdRole).toString();
        const bool active = document->activeScene->camera().id == id;
        menu.addAction("Look Through", this, [this, id]() { lookThrough(id); })
            ->setEnabled(!active);
        menu.addAction("Add Camera Bookmark", this, &ScenePanel::addCameraBookmark);
        menu.addAction("Delete Camera", this, &ScenePanel::deleteSelected)
            ->setEnabled(document->activeScene->cameras.size() > 1);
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
