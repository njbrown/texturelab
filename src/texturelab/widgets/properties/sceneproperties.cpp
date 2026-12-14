// The Properties panel for presentation scene items (spec §C5.2): the
// camera, environment, post, a light or the object. Each setting is an
// ordinary Prop and editor, and each edit one SceneEditCommand on the
// document's stack (slider drags merge into one step).

#include "propertieswidget.h"
#include "propwidgets.h"

#include "../../document.h"
#include "../../props.h"
#include "../../scene.h"
#include "../../undo/documentcommands.h"

#include <QLabel>
#include <QPushButton>
#include <QTimer>
#include <QVBoxLayout>
#include <QtMath>
#include <cmath>
#include "package/assetstore.h"

namespace {
// The document's assets of one kind ("model", "environment"), in panel order.
QStringList assetsOfKind(const TextureDocument& doc, const QString& kind)
{
    QStringList ids;
    for (const auto& id : doc.assetIds())
        if (AssetStore::instance().info(id).kind == kind)
            ids << id;
    return ids;
}
} // namespace

namespace {

// Linear light colour <-> the display colour the picker shows.
QColor toDisplay(const QVector3D& linear)
{
    auto c = [](float v) { return qBound(0.0, std::pow(double(qMax(0.0f, v)), 1.0 / 2.2), 1.0); };
    QColor color;
    color.setRgbF(c(linear.x()), c(linear.y()), c(linear.z()));
    return color;
}

QVector3D toLinear(const QColor& color)
{
    auto c = [](double v) { return float(std::pow(v, 2.2)); };
    return QVector3D(c(color.redF()), c(color.greenF()), c(color.blueF()));
}

} // namespace

void PropertiesWidget::setSceneItem(const TextureDocumentPtr& documentRef,
                                    const ScenePtr& sceneRef, SceneItemKind item,
                                    const QString& itemIdRef, QUndoStack* stack)
{
    // Copies: a rebuild passes this panel's own members, which
    // clearSelection() resets.
    const TextureDocumentPtr document = documentRef;
    const ScenePtr scene = sceneRef;
    const QString itemId = itemIdRef;
    clearSelection();
    if (!document || !scene)
        return;
    displayMode = PropertyDisplayMode::Scene;
    sceneDocument = document;
    shownScene = scene;
    shownSceneItem = item;
    shownSceneItemId = itemId;
    sceneStack = stack;

    auto* layout = static_cast<QVBoxLayout*>(this->layout());
    const SceneLight* light = nullptr;
    int lightIndex = -1;
    for (int i = 0; i < scene->lights.size(); ++i)
        if (scene->lights[i].id == itemId) {
            light = &scene->lights[i];
            lightIndex = i;
        }
    if (item == SceneItemKind::Light && !light)
        return;

    auto title = [&](const QString& text) {
        auto* label = new QLabel(text);
        label->setObjectName("PropSectionTitle"); // styled in app.qss.in
        layout->addWidget(label);
    };

    // One undoable edit of the shown scene. `key` merges consecutive edits
    // of the same setting (a drag) into one step.
    auto edit = [this](const QString& text, const QString& key,
                       const std::function<void(PresentationScene&)>& change) {
        if (!shownScene || !sceneStack)
            return;
        PresentationScene after = *shownScene;
        change(after);
        if (after == *shownScene)
            return;
        pushingSceneEdit = true;
        sceneStack->push(new SceneEditCommand(sceneDocument, shownScene, *shownScene, after,
                                              text,
                                              key.isEmpty() ? QString() : shownScene->id + key));
        pushingSceneEdit = false;
    };
    // Rebuild once the current signal has returned (the editor sending it
    // is about to be deleted).
    auto rebuildSoon = [this]() {
        QTimer::singleShot(0, this, [this]() {
            if (displayMode == PropertyDisplayMode::Scene && shownScene)
                setSceneItem(sceneDocument, shownScene, shownSceneItem, shownSceneItemId,
                             sceneStack);
        });
    };
    // The props live as long as their editors.
    auto own = [](QWidget* widget, Prop* prop) {
        QObject::connect(widget, &QObject::destroyed, [prop]() { delete prop; });
    };

    auto addFloat = [&](const QString& name, double value, double min, double max,
                        double step, const QString& key,
                        const std::function<void(PresentationScene&, float)>& apply) {
        auto* prop = new FloatProp();
        prop->displayName = name;
        prop->value = value;
        prop->minValue = min;
        prop->maxValue = max;
        prop->step = step;
        auto* widget = new FloatPropWidget();
        widget->setProp(prop);
        own(widget, prop);
        propWidgets.append(widget);
        connect(widget, &FloatPropWidget::valueChanged, this, [=](float v) {
            edit(name, key, [&](PresentationScene& s) { apply(s, v); });
        });
        layout->addWidget(widget);
    };
    auto addEnum = [&](const QString& name, const QStringList& values, int index,
                       const std::function<void(PresentationScene&, int)>& apply,
                       bool rebuild = false) {
        auto* prop = new EnumProp();
        prop->displayName = name;
        prop->values = values;
        prop->index = qMax(0, index);
        auto* widget = new EnumPropWidget();
        widget->setProp(prop);
        own(widget, prop);
        propWidgets.append(widget);
        connect(widget, &EnumPropWidget::valueChanged, this, [=](int v) {
            edit(name, QString(), [&](PresentationScene& s) { apply(s, v); });
            if (rebuild)
                rebuildSoon();
        });
        layout->addWidget(widget);
    };
    auto addBool = [&](const QString& name, bool value,
                       const std::function<void(PresentationScene&, bool)>& apply,
                       bool rebuild = false) {
        auto* prop = new BoolProp();
        prop->displayName = name;
        prop->value = value;
        auto* widget = new BoolPropWidget();
        widget->setProp(prop);
        own(widget, prop);
        propWidgets.append(widget);
        connect(widget, &BoolPropWidget::valueChanged, this, [=](bool v) {
            edit(name, QString(), [&](PresentationScene& s) { apply(s, v); });
            if (rebuild)
                rebuildSoon();
        });
        layout->addWidget(widget);
    };
    auto addColor = [&](const QString& name, const QColor& value, const QString& key,
                        const std::function<void(PresentationScene&, const QColor&)>& apply) {
        auto* prop = new ColorProp();
        prop->displayName = name;
        prop->value = value;
        auto* widget = new ColorPropWidget();
        widget->setProp(prop);
        own(widget, prop);
        propWidgets.append(widget);
        // Live while the picker is open; the commit (or a cancel back to
        // the start) merges into the same step.
        auto apply2 = [=](const QColor& c) {
            edit(name, key, [&](PresentationScene& s) { apply(s, c); });
        };
        connect(widget, &ColorPropWidget::valuePreviewed, this, apply2);
        connect(widget, &ColorPropWidget::valueChanged, this, apply2);
        layout->addWidget(widget);
    };
    auto addString = [&](const QString& name, const QString& value,
                         const std::function<void(PresentationScene&, const QString&)>& apply) {
        auto* prop = new StringProp();
        prop->displayName = name;
        prop->value = value;
        auto* widget = new StringPropWidget();
        widget->setProp(prop);
        own(widget, prop);
        propWidgets.append(widget);
        connect(widget, &StringPropWidget::valueChanged, this, [=](const QString& v) {
            edit("Rename", QString(), [&](PresentationScene& s) { apply(s, v); });
        });
        layout->addWidget(widget);
    };
    auto addButton = [&](const QString& text, const std::function<void()>& onClick) {
        auto* button = new QPushButton(text);
        connect(button, &QPushButton::clicked, this, onClick);
        layout->addWidget(button);
    };

    const PresentationScene& s = *scene;
    switch (item) {
    case SceneItemKind::Camera: {
        // A bookmark by id; none is the active one.
        int index = s.activeCamera;
        for (int i = 0; i < s.cameras.size(); ++i)
            if (s.cameras[i].id == itemId)
                index = i;
        index = qBound(0, index, int(s.cameras.size()) - 1);
        const SceneCamera& cam = s.cameras[index];
        const QString id = cam.id;
        auto with = [id](PresentationScene& x, const std::function<void(SceneCamera&)>& f) {
            for (auto& c : x.cameras)
                if (c.id == id)
                    f(c);
        };
        title(index == s.activeCamera ? "Camera (looking through)" : "Camera");
        addString("Name", cam.name, [=](PresentationScene& x, const QString& v) {
            with(x, [&](SceneCamera& c) { c.name = v; });
        });
        if (index != s.activeCamera)
            addButton("Look Through", [=]() {
                edit("Switch Camera", QString(), [=](PresentationScene& x) {
                    for (int i = 0; i < x.cameras.size(); ++i)
                        if (x.cameras[i].id == id)
                            x.activeCamera = i;
                });
                rebuildSoon();
            });
        addBool("Lock", cam.locked, [=](PresentationScene& x, bool v) {
            with(x, [&](SceneCamera& c) { c.locked = v; });
        });
        addFloat("Field of View", cam.fov, 10, 120, 1, "fov." + id,
                 [=](PresentationScene& x, float v) { with(x, [&](SceneCamera& c) { c.fov = v; }); });
        addFloat("Distance", cam.distance, 0.5, 100, 0.1, "distance." + id,
                 [=](PresentationScene& x, float v) {
                     with(x, [&](SceneCamera& c) { c.distance = v; });
                 });
        addFloat("Yaw", cam.yaw, -180, 180, 1, "yaw." + id,
                 [=](PresentationScene& x, float v) { with(x, [&](SceneCamera& c) { c.yaw = v; }); });
        addFloat("Pitch", cam.pitch, -89, 89, 1, "pitch." + id,
                 [=](PresentationScene& x, float v) {
                     with(x, [&](SceneCamera& c) { c.pitch = v; });
                 });
        addButton("Reset Camera", [=]() {
            edit("Reset Camera", QString(), [=](PresentationScene& x) {
                with(x, [](SceneCamera& c) {
                    SceneCamera fresh;
                    fresh.id = c.id;
                    fresh.name = c.name;
                    fresh.fov = c.fov;
                    fresh.locked = c.locked;
                    c = fresh;
                });
            });
            rebuildSoon();
        });

        title("Render");
        addFloat("Width", s.render.width, 16, SceneRender::MaxSize, 1, "render.width",
                 [](PresentationScene& x, float v) { x.render.width = qRound(v); });
        addFloat("Height", s.render.height, 16, SceneRender::MaxSize, 1, "render.height",
                 [](PresentationScene& x, float v) { x.render.height = qRound(v); });
        addBool("Frame Guide", s.render.frameGuide,
                [](PresentationScene& x, bool v) { x.render.frameGuide = v; });
        break;
    }
    case SceneItemKind::Environment: {
        title("Environment");
        QStringList names;
        int current = -1;
        const auto& envs = PresentationScene::builtinEnvironments();
        for (int i = 0; i < envs.size(); ++i) {
            names << envs[i].displayName;
            if (envs[i].id == s.environment)
                current = i;
        }
        // The file's own HDRs (Project panel › Environments).
        const QStringList embedded = assetsOfKind(*document, QStringLiteral("environment"));
        for (const auto& id : embedded) {
            if (AssetStore::refForId(id) == s.environment)
                current = int(names.size());
            names << document->assetName(id);
        }
        const int builtins = int(envs.size());
        addEnum("Environment", names, current, [embedded, builtins](PresentationScene& x, int i) {
            if (i >= builtins) {
                x.environment = AssetStore::refForId(embedded.value(i - builtins));
                return;
            }
            const auto& env = PresentationScene::builtinEnvironments().value(i);
            x.environment = env.id;
            x.environmentRotation = env.rotation; // its best side to the camera
        }, true);
        addFloat("Rotation", s.environmentRotation, -180, 180, 1, "envRotation",
                 [](PresentationScene& x, float v) { x.environmentRotation = v; });
        addFloat("Intensity", s.view.environmentIntensity, 0, 4, 0.05, "envIntensity",
                 [](PresentationScene& x, float v) { x.view.environmentIntensity = v; });
        addBool("Lights the Model", s.view.environmentLighting,
                [](PresentationScene& x, bool v) { x.view.environmentLighting = v; });

        title("Background");
        addEnum("Background", {"Environment", "Blurred Environment", "Colour", "Gradient",
                               "Transparent"},
                int(s.view.background), [](PresentationScene& x, int i) {
                    x.view.background = ViewSettings::Background(i);
                }, true);
        using B = ViewSettings::Background;
        if (s.view.background == B::Blurred)
            addFloat("Blur", s.view.backgroundBlur, 0, 1, 0.01, "blur",
                     [](PresentationScene& x, float v) { x.view.backgroundBlur = v; });
        if (s.view.background == B::Color || s.view.background == B::Transparent)
            addColor(s.view.background == B::Transparent ? "Colour (when opaque)" : "Colour",
                     s.view.backgroundColor, "bgColor",
                     [](PresentationScene& x, const QColor& c) { x.view.backgroundColor = c; });
        if (s.view.background == B::Gradient) {
            addColor("Top", s.view.gradientTop, "gradientTop",
                     [](PresentationScene& x, const QColor& c) { x.view.gradientTop = c; });
            addColor("Bottom", s.view.gradientBottom, "gradientBottom",
                     [](PresentationScene& x, const QColor& c) { x.view.gradientBottom = c; });
        }
        break;
    }
    case SceneItemKind::Post: {
        title("Post");
        addEnum("Tonemapper", {"ACES", "Neutral", "None"}, int(s.view.tonemapper),
                [](PresentationScene& x, int i) {
                    x.view.tonemapper = ViewSettings::Tonemapper(i);
                });
        addFloat("Exposure", s.view.exposure, -5, 5, 0.05, "exposure",
                 [](PresentationScene& x, float v) { x.view.exposure = v; });
        addFloat("Vignette", s.view.vignette, 0, 1, 0.01, "vignette",
                 [](PresentationScene& x, float v) { x.view.vignette = v; });
        addFloat("Sharpen", s.view.sharpen, 0, 1, 0.01, "sharpen",
                 [](PresentationScene& x, float v) { x.view.sharpen = v; });
        const QList<int> samples = {0, 2, 4, 8};
        addEnum("Antialiasing", {"Off", "2x MSAA", "4x MSAA", "8x MSAA"},
                samples.indexOf(s.view.msaaSamples <= 1 ? 0 : s.view.msaaSamples),
                [samples](PresentationScene& x, int i) { x.view.msaaSamples = samples.value(i); });
        const QList<int> factors = {1, 2, 4};
        addEnum("Capture Supersampling", {"1x", "2x", "4x"}, factors.indexOf(s.supersampling),
                [factors](PresentationScene& x, int i) { x.supersampling = factors.value(i, 2); });
        break;
    }
    case SceneItemKind::Light: {
        title("Light");
        const QString id = light->id;
        auto with = [id](PresentationScene& x, const std::function<void(SceneLight&)>& f) {
            for (auto& l : x.lights)
                if (l.id == id)
                    f(l);
        };
        addString("Name", light->name, [=](PresentationScene& x, const QString& v) {
            with(x, [&](SceneLight& l) { l.name = v; });
        });
        addEnum("Type", {"Directional", "Point", "Spot"}, int(light->type),
                [=](PresentationScene& x, int i) {
                    with(x, [&](SceneLight& l) {
                        const auto type = SceneLight::Type(i);
                        // Keep it lighting the object from the same side.
                        if (l.type == SceneLight::Type::Directional &&
                            type != SceneLight::Type::Directional) {
                            l.position = -l.aimDirection() * 6.0f;
                            l.target = QVector3D();
                            if (l.intensity < 5.0f)
                                l.intensity = 40.0f;
                        }
                        else if (l.type != SceneLight::Type::Directional &&
                                 type == SceneLight::Type::Directional) {
                            l.direction = (l.target - l.position).normalized();
                            if (l.type == SceneLight::Type::Point || l.direction.isNull())
                                l.direction = (-l.position).normalized();
                            if (l.direction.isNull())
                                l.direction = QVector3D(0, -1, 0);
                            l.intensity = qMin(l.intensity, 3.0f);
                        }
                        l.type = type;
                    });
                }, true);
        addBool("Visible", light->visible, [=](PresentationScene& x, bool v) {
            with(x, [&](SceneLight& l) { l.visible = v; });
        });
        addColor("Colour", toDisplay(light->color), "light.color." + id,
                 [=](PresentationScene& x, const QColor& c) {
                     with(x, [&](SceneLight& l) { l.color = toLinear(c); });
                 });
        addFloat("Intensity", light->intensity, 0, 20, 0.05, "light.intensity." + id,
                 [=](PresentationScene& x, float v) {
                     with(x, [&](SceneLight& l) { l.intensity = v; });
                 });
        if (light->type == SceneLight::Type::Directional) {
            addFloat("Azimuth", light->azimuth(), -180, 180, 1, "light.azimuth." + id,
                     [=](PresentationScene& x, float v) {
                         with(x, [&](SceneLight& l) { l.setAngles(v, l.elevation()); });
                     });
            addFloat("Elevation", light->elevation(), -89, 89, 1, "light.elevation." + id,
                     [=](PresentationScene& x, float v) {
                         with(x, [&](SceneLight& l) { l.setAngles(l.azimuth(), v); });
                     });
        }
        else {
            const char* axes[] = {"X", "Y", "Z"};
            for (int axis = 0; axis < 3; ++axis)
                addFloat(QString("Position %1").arg(axes[axis]), light->position[axis], -20, 20,
                         0.1, QString("light.position%1.").arg(axis) + id,
                         [=](PresentationScene& x, float v) {
                             with(x, [&](SceneLight& l) { l.position[axis] = v; });
                         });
            addFloat("Range (0: unlimited)", light->range, 0, 100, 0.5, "light.range." + id,
                     [=](PresentationScene& x, float v) {
                         with(x, [&](SceneLight& l) { l.range = v; });
                     });
        }
        if (light->type == SceneLight::Type::Spot) {
            const char* axes[] = {"X", "Y", "Z"};
            for (int axis = 0; axis < 3; ++axis)
                addFloat(QString("Target %1").arg(axes[axis]), light->target[axis], -20, 20, 0.1,
                         QString("light.target%1.").arg(axis) + id,
                         [=](PresentationScene& x, float v) {
                             with(x, [&](SceneLight& l) { l.target[axis] = v; });
                         });
            addFloat("Cone Angle", light->outerAngle, 1, 89, 0.5, "light.outer." + id,
                     [=](PresentationScene& x, float v) {
                         with(x, [&](SceneLight& l) {
                             l.outerAngle = v;
                             l.innerAngle = qMin(l.innerAngle, v);
                         });
                     });
            addFloat("Inner Angle", light->innerAngle, 0, 89, 0.5, "light.inner." + id,
                     [=](PresentationScene& x, float v) {
                         with(x, [&](SceneLight& l) { l.innerAngle = qMin(v, l.outerAngle); });
                     });
        }

        // Shadows (spec §C4). At most four lights cast; past that the
        // toggle explains why it does nothing.
        {
            title("Shadow");
            addBool("Cast Shadows", light->shadow.enabled, [=](PresentationScene& x, bool v) {
                with(x, [&](SceneLight& l) { l.shadow.enabled = v; });
            }, true);
            int casterRank = 0;
            for (int i = 0; i < lightIndex; ++i)
                casterRank += s.lights[i].visible && s.lights[i].castsShadow();
            if (light->shadow.enabled && casterRank >= PresentationScene::MaxShadowCasters) {
                auto* note = new QLabel(QString("Only the first %1 lights cast shadows.")
                                            .arg(PresentationScene::MaxShadowCasters));
                note->setWordWrap(true);
                note->setEnabled(false);
                layout->addWidget(note);
            }
            if (light->shadow.enabled) {
                const QList<int> sizes{256, 512, 1024, 2048};
                addEnum("Resolution", {"256", "512", "1024", "2048"},
                        qMax(0, sizes.indexOf(light->shadow.resolution)),
                        [=](PresentationScene& x, int i) {
                            with(x, [&](SceneLight& l) { l.shadow.resolution = sizes.value(i, 2048); });
                        });
                addFloat("Softness", light->shadow.softness, 0, 8, 0.1, "light.softness." + id,
                         [=](PresentationScene& x, float v) {
                             with(x, [&](SceneLight& l) { l.shadow.softness = v; });
                         });
                addFloat("Bias", light->shadow.bias * 1000.0f, 0, 10, 0.05, "light.bias." + id,
                         [=](PresentationScene& x, float v) {
                             with(x, [&](SceneLight& l) { l.shadow.bias = v / 1000.0f; });
                         });
            }
        }
        break;
    }
    case SceneItemKind::Object: {
        const SceneObject* object = s.object(itemId);
        if (!object && !s.objects.isEmpty())
            object = &s.objects.first();
        if (!object)
            break;
        const QString id = object->id;
        auto with = [id](PresentationScene& x, const std::function<void(SceneObject&)>& f) {
            if (SceneObject* o = x.object(id))
                f(*o);
        };
        title("Object");
        addString("Name", object->name, [=](PresentationScene& x, const QString& v) {
            with(x, [&](SceneObject& o) { o.name = v; });
        });
        QStringList meshNames;
        int meshIndex = -1;
        const auto& meshes = PresentationScene::builtinMeshes();
        for (int i = 0; i < meshes.size(); ++i) {
            meshNames << meshes[i].displayName;
            if (meshes[i].id == object->mesh)
                meshIndex = i;
        }
        // The file's own models (Project panel › Models).
        const QStringList models = assetsOfKind(*document, QStringLiteral("model"));
        for (const auto& modelId : models) {
            if (AssetStore::refForId(modelId) == object->mesh)
                meshIndex = int(meshNames.size());
            meshNames << document->assetName(modelId);
        }
        const int builtinCount = int(meshes.size());
        addEnum("Mesh", meshNames, meshIndex, [=](PresentationScene& x, int i) {
            with(x, [&](SceneObject& o) {
                o.mesh = i >= builtinCount ? AssetStore::refForId(models.value(i - builtinCount))
                                           : PresentationScene::builtinMeshes().value(i).id;
            });
        });
        addBool("Visible", object->visible, [=](PresentationScene& x, bool v) {
            with(x, [&](SceneObject& o) { o.visible = v; });
        });
        addBool("Cast Shadows", object->castShadows, [=](PresentationScene& x, bool v) {
            with(x, [&](SceneObject& o) { o.castShadows = v; });
        });
        addBool("Receive Shadows", object->receiveShadows, [=](PresentationScene& x, bool v) {
            with(x, [&](SceneObject& o) { o.receiveShadows = v; });
        });

        title("Transform");
        const char* axes[] = {"X", "Y", "Z"};
        for (int axis = 0; axis < 3; ++axis)
            addFloat(QString("Position %1").arg(axes[axis]), object->position[axis], -50, 50, 0.05,
                     QString("object.t%1.").arg(axis) + id, [=](PresentationScene& x, float v) {
                         with(x, [&](SceneObject& o) { o.position[axis] = v; });
                     });
        for (int axis = 0; axis < 3; ++axis)
            addFloat(QString("Rotation %1").arg(axes[axis]), object->rotation[axis], -180, 180, 1,
                     QString("object.r%1.").arg(axis) + id, [=](PresentationScene& x, float v) {
                         with(x, [&](SceneObject& o) { o.rotation[axis] = v; });
                     });
        const bool uniform = object->scale.x() == object->scale.y() &&
                             object->scale.y() == object->scale.z();
        if (uniform)
            addFloat("Scale", object->scale.x(), 0.01, 20, 0.01, "object.s." + id,
                     [=](PresentationScene& x, float v) {
                         with(x, [&](SceneObject& o) { o.scale = QVector3D(v, v, v); });
                     });
        else
            for (int axis = 0; axis < 3; ++axis)
                addFloat(QString("Scale %1").arg(axes[axis]), object->scale[axis], 0.01, 20, 0.01,
                         QString("object.s%1.").arg(axis) + id, [=](PresentationScene& x, float v) {
                             with(x, [&](SceneObject& o) { o.scale[axis] = v; });
                         });

        // Which texture it shows: the one being edited, or a fixed one.
        title("Material");
        QStringList textureNames{"The Texture Being Edited"};
        QStringList textureIds{QString()};
        for (const auto& t : document->textures) {
            if (t->isShader())
                continue; // used through graphs, not shown on its own
            textureNames << t->name;
            textureIds << t->textureId;
        }
        addEnum("Texture", textureNames, qMax(0, textureIds.indexOf(object->texture)),
                [=](PresentationScene& x, int i) {
                    with(x, [&](SceneObject& o) { o.texture = textureIds.value(i); });
                });
        addFloat("Tiling U", object->tiling.x(), 0.1, 20, 0.1, "object.tilingU." + id,
                 [=](PresentationScene& x, float v) {
                     with(x, [&](SceneObject& o) { o.tiling.setX(v); });
                 });
        addFloat("Tiling V", object->tiling.y(), 0.1, 20, 0.1, "object.tilingV." + id,
                 [=](PresentationScene& x, float v) {
                     with(x, [&](SceneObject& o) { o.tiling.setY(v); });
                 });
        addFloat("Height Scale", object->heightScale, 0, 1, 0.01, "heightScale." + id,
                 [=](PresentationScene& x, float v) {
                     with(x, [&](SceneObject& o) { o.heightScale = v; });
                 });

        // Material slot -> the texture's channel feeding it (spec §C3
        // "channels"): a channel can feed another slot, or none.
        title("Channels");
        const QStringList slotNames{"Albedo", "Normal", "Metalness", "Roughness",
                                    "Height", "AO",     "Alpha"};
        QStringList choices{"None"};
        choices << slotNames;
        const QStringList& slotKeys = SceneObject::materialSlots();
        for (int i = 0; i < slotKeys.size(); ++i) {
            const QString slot = slotKeys[i];
            const QString channel = object->channelFor(slot);
            const int current = channel.isEmpty() ? 0 : int(slotKeys.indexOf(channel)) + 1;
            addEnum(slotNames[i], choices, current, [=](PresentationScene& x, int choice) {
                with(x, [&](SceneObject& o) {
                    const QString picked = choice == 0 ? QString() : slotKeys.value(choice - 1);
                    if (picked == slot)
                        o.channels.remove(slot);
                    else
                        o.channels.insert(slot, picked);
                });
            });
        }
        break;
    }
    case SceneItemKind::Floor: {
        if (!s.hasFloor)
            break;
        title("Shadow Catcher");
        auto* note = new QLabel("Invisible, but shows the shadows that fall on it. On a "
                                "transparent background they become alpha.");
        note->setWordWrap(true);
        note->setEnabled(false);
        layout->addWidget(note);
        addString("Name", s.floor.name,
                  [](PresentationScene& x, const QString& v) { x.floor.name = v; });
        addBool("Snap Under Objects", s.floor.snapToObject, [](PresentationScene& x, bool v) {
            // Unsnapping keeps it where it is.
            x.floor.height = x.floorHeight();
            x.floor.snapToObject = v;
        }, true);
        if (!s.floor.snapToObject)
            addFloat("Height", s.floor.height, -20, 20, 0.05, "floor.height",
                     [](PresentationScene& x, float v) { x.floor.height = v; });
        addFloat("Size", s.floor.size, 1, 100, 0.5, "floor.size",
                 [](PresentationScene& x, float v) { x.floor.size = v; });
        addFloat("Shadow Opacity", s.floor.opacity, 0, 1, 0.01, "floor.opacity",
                 [](PresentationScene& x, float v) { x.floor.opacity = v; });
        addBool("Visible", s.floor.visible,
                [](PresentationScene& x, bool v) { x.floor.visible = v; });
        break;
    }
    }
    layout->addStretch(1);
}

void PropertiesWidget::sceneChanged(const ScenePtr& scene)
{
    if (displayMode != PropertyDisplayMode::Scene || scene != shownScene || pushingSceneEdit)
        return;
    setSceneItem(sceneDocument, shownScene, shownSceneItem, shownSceneItemId, sceneStack);
}
