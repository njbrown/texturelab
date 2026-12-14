#include "scene.h"

#include "meshdata.h"
#include "package/assetstore.h"

#include "iblsampler.h"

#include <QBuffer>
#include <QFile>
#include <QImage>

#include <QQuaternion>
#include <QtMath>
#include <QSet>
#include <cmath>
#include <limits>

namespace {

QJsonArray vec3(const QVector3D& v)
{
    return QJsonArray{double(v.x()), double(v.y()), double(v.z())};
}

// Positions computed from angles: rounded, so reading and writing a scene
// gives back the same numbers.
QJsonArray roundedVec3(const QVector3D& v)
{
    auto r = [](float x) { return std::round(double(x) * 1e4) / 1e4; };
    return QJsonArray{r(v.x()), r(v.y()), r(v.z())};
}

QVector3D toVec3(const QJsonValue& value, const QVector3D& fallback)
{
    const QJsonArray a = value.toArray();
    if (a.size() != 3)
        return fallback;
    return QVector3D(float(a[0].toDouble()), float(a[1].toDouble()), float(a[2].toDouble()));
}

// Background colours are display (sRGB) values, 0..1: they're composited
// after tonemapping, so what's picked is what's rendered.
QJsonArray color3(const QColor& c)
{
    return QJsonArray{c.redF(), c.greenF(), c.blueF()};
}

QColor toColor(const QJsonValue& value, const QColor& fallback)
{
    const QJsonArray a = value.toArray();
    if (a.size() != 3)
        return fallback;
    QColor c;
    c.setRgbF(qBound(0.0f, float(a[0].toDouble()), 1.0f),
              qBound(0.0f, float(a[1].toDouble()), 1.0f),
              qBound(0.0f, float(a[2].toDouble()), 1.0f));
    return c;
}

const char* backgroundName(ViewSettings::Background b)
{
    switch (b) {
    case ViewSettings::Background::Hdri:
        return "hdri";
    case ViewSettings::Background::Blurred:
        return "blurred";
    case ViewSettings::Background::Color:
        return "color";
    case ViewSettings::Background::Gradient:
        return "gradient";
    case ViewSettings::Background::Transparent:
        return "transparent";
    }
    return "hdri";
}

ViewSettings::Background backgroundFromName(const QString& name, ViewSettings::Background fallback)
{
    using B = ViewSettings::Background;
    for (B b : {B::Hdri, B::Blurred, B::Color, B::Gradient, B::Transparent})
        if (name == QLatin1String(backgroundName(b)))
            return b;
    return fallback;
}

const char* tonemapperName(ViewSettings::Tonemapper t)
{
    switch (t) {
    case ViewSettings::Tonemapper::Aces:
        return "aces";
    case ViewSettings::Tonemapper::Neutral:
        return "neutral";
    case ViewSettings::Tonemapper::None:
        return "none";
    }
    return "aces";
}

ViewSettings::Tonemapper tonemapperFromName(const QString& name, ViewSettings::Tonemapper fallback)
{
    using T = ViewSettings::Tonemapper;
    for (T t : {T::Aces, T::Neutral, T::None})
        if (name == QLatin1String(tonemapperName(t)))
            return t;
    return fallback;
}

float number(const QJsonObject& o, const char* key, float fallback)
{
    const QJsonValue v = o.value(QLatin1String(key));
    return v.isDouble() ? float(v.toDouble()) : fallback;
}

} // namespace

// --- lights -----------------------------------------------------------------

float SceneLight::azimuth() const
{
    const QVector3D from = -direction.normalized();
    return qRadiansToDegrees(std::atan2(-from.x(), -from.z()));
}

float SceneLight::elevation() const
{
    const QVector3D from = -direction.normalized();
    return qRadiansToDegrees(std::asin(qBound(-1.0f, from.y(), 1.0f)));
}

void SceneLight::setAngles(float azimuthDegrees, float elevationDegrees)
{
    const float az = qDegreesToRadians(azimuthDegrees);
    const float el = qDegreesToRadians(elevationDegrees);
    // From the default camera at -Z looking at the origin, right is -X.
    const QVector3D from(-std::sin(az) * std::cos(el), std::sin(el),
                         -std::cos(az) * std::cos(el));
    direction = -from;
}

QVector3D SceneLight::aimDirection() const
{
    if (type == Type::Spot) {
        const QVector3D d = target - position;
        return d.lengthSquared() > 1e-8f ? d.normalized() : QVector3D(0, -1, 0);
    }
    return direction.lengthSquared() > 1e-8f ? direction.normalized() : QVector3D(0, -1, 0);
}

static const char* lightTypeName(SceneLight::Type type)
{
    switch (type) {
    case SceneLight::Type::Point:
        return "point";
    case SceneLight::Type::Spot:
        return "spot";
    default:
        return "directional";
    }
}

QJsonObject SceneLight::toJson() const
{
    QJsonObject o = extra;
    o.insert("id", id);
    o.insert("name", name);
    o.insert("type", lightTypeName(type));
    o.insert("color", vec3(color));
    o.insert("intensity", double(intensity));
    for (const char* key : {"direction", "position", "range", "target", "innerAngle", "outerAngle"})
        o.remove(key);
    if (type == Type::Directional) {
        o.insert("direction", vec3(direction));
    }
    else {
        o.insert("position", vec3(position));
        o.insert("range", double(range));
    }
    if (type == Type::Spot) {
        o.insert("target", vec3(target));
        o.insert("innerAngle", double(innerAngle));
        o.insert("outerAngle", double(outerAngle));
    }
    QJsonObject shadowJson = o.value("shadow").toObject();
    shadowJson.insert("enabled", shadow.enabled);
    shadowJson.insert("resolution", shadow.resolution);
    shadowJson.insert("softness", double(shadow.softness));
    shadowJson.insert("bias", double(shadow.bias));
    o.insert("shadow", shadowJson);
    o.insert("visible", visible);
    return o;
}

SceneLight SceneLight::fromJson(const QJsonObject& json)
{
    SceneLight l;
    l.extra = json;
    l.id = json.value("id").toString();
    l.name = json.value("name").toString(QStringLiteral("Light"));
    const QString type = json.value("type").toString();
    l.type = type == QLatin1String("point")  ? Type::Point
             : type == QLatin1String("spot") ? Type::Spot
                                             : Type::Directional;
    l.color = toVec3(json.value("color"), l.color);
    l.intensity = number(json, "intensity", l.intensity);
    l.direction = toVec3(json.value("direction"), l.direction);
    if (l.direction.isNull())
        l.direction = QVector3D(0, -1, 0);
    l.position = toVec3(json.value("position"), l.position);
    l.range = qMax(0.0f, number(json, "range", l.range));
    l.target = toVec3(json.value("target"), l.target);
    l.outerAngle = qBound(1.0f, number(json, "outerAngle", l.outerAngle), 89.0f);
    l.innerAngle = qBound(0.0f, number(json, "innerAngle", l.innerAngle), l.outerAngle);
    const QJsonObject shadowJson = json.value("shadow").toObject();
    l.shadow.enabled = shadowJson.value("enabled").toBool(false);
    l.shadow.resolution =
        qBound(256, shadowJson.value("resolution").toInt(l.shadow.resolution), 2048);
    l.shadow.softness = qBound(0.0f, number(shadowJson, "softness", l.shadow.softness), 16.0f);
    l.shadow.bias = qBound(0.0f, number(shadowJson, "bias", l.shadow.bias), 0.05f);
    l.visible = json.value("visible").toBool(true);
    return l;
}

bool SceneLight::operator==(const SceneLight& o) const { return toJson() == o.toJson(); }

// --- floor ------------------------------------------------------------------

bool SceneFloor::isFloor(const QJsonObject& object)
{
    return object.value("material").toObject().value("shadowCatcher").toBool(false);
}

QJsonObject SceneFloor::toJson() const
{
    QJsonObject o = extra;
    o.insert("id", id);
    o.insert("name", name);
    o.insert("mesh", QStringLiteral("builtin:plane_xz"));
    QJsonObject transform = o.value("transform").toObject();
    transform.insert("t", QJsonArray{0.0, double(height), 0.0});
    transform.insert("s", QJsonArray{double(size), 1.0, double(size)});
    o.insert("transform", transform);
    QJsonObject material = o.value("material").toObject();
    material.insert("shadowCatcher", true);
    material.insert("shadowOpacity", double(opacity));
    o.insert("material", material);
    o.insert("snapToObject", snapToObject);
    o.insert("visible", visible);
    return o;
}

SceneFloor SceneFloor::fromJson(const QJsonObject& json)
{
    SceneFloor f;
    f.extra = json;
    f.id = json.value("id").toString(f.id);
    f.name = json.value("name").toString(f.name);
    const QJsonObject transform = json.value("transform").toObject();
    const QJsonArray t = transform.value("t").toArray();
    if (t.size() == 3)
        f.height = float(t[1].toDouble(f.height));
    const QJsonArray scale = transform.value("s").toArray();
    if (scale.size() == 3)
        f.size = qBound(0.1f, float(qMax(scale[0].toDouble(), scale[2].toDouble())), 1000.0f);
    f.opacity = qBound(0.0f, number(json.value("material").toObject(), "shadowOpacity", 1.0f),
                       1.0f);
    f.snapToObject = json.value("snapToObject").toBool(false);
    f.visible = json.value("visible").toBool(true);
    return f;
}

// --- camera -----------------------------------------------------------------

QVector3D SceneCamera::position() const
{
    // As Viewer3D builds its view: (0, 0, -distance) turned by pitch, then yaw.
    const auto rotation = QQuaternion::fromEulerAngles(pitch, yaw, 0);
    return target + rotation.rotatedVector(QVector3D(0, 0, -distance));
}

void SceneCamera::lookFrom(const QVector3D& eye)
{
    const QVector3D d = eye - target;
    distance = qMax(0.01f, d.length());
    const QVector3D n = d / distance;
    pitch = qRadiansToDegrees(std::asin(qBound(-1.0f, n.y(), 1.0f)));
    yaw = qRadiansToDegrees(std::atan2(-n.x(), -n.z()));
}

bool SceneCamera::sameView(const SceneCamera& o) const
{
    return yaw == o.yaw && pitch == o.pitch && distance == o.distance &&
           target == o.target && fov == o.fov;
}

bool SceneCamera::operator==(const SceneCamera& o) const
{
    return sameView(o) && id == o.id && name == o.name && locked == o.locked &&
           extra == o.extra;
}

QJsonObject SceneCamera::toJson() const
{
    QJsonObject cam = extra;
    cam.insert("id", id);
    cam.insert("name", name);
    cam.insert("position", roundedVec3(position()));
    cam.insert("target", vec3(target));
    cam.insert("fov", double(fov));
    if (locked)
        cam.insert("locked", true);
    else
        cam.remove("locked");
    return cam;
}

SceneCamera SceneCamera::fromJson(const QJsonObject& cam)
{
    SceneCamera c;
    c.extra = cam;
    for (const char* key : {"id", "name", "position", "target", "fov", "locked"})
        c.extra.remove(key);
    c.id = cam.value("id").toString(c.id);
    c.name = cam.value("name").toString(c.name);
    c.target = toVec3(cam.value("target"), c.target);
    c.fov = qBound(5.0f, number(cam, "fov", c.fov), 120.0f);
    if (cam.contains("position"))
        c.lookFrom(toVec3(cam.value("position"), c.position()));
    c.locked = cam.value("locked").toBool(false);
    return c;
}

// --- objects ----------------------------------------------------------------

const QStringList& SceneObject::materialSlots()
{
    static const QStringList list = {"albedo", "normal", "metalness", "roughness",
                                     "height", "ao",     "alpha"};
    return list;
}

QMatrix4x4 SceneObject::matrix() const
{
    QMatrix4x4 m;
    m.translate(position);
    m.rotate(rotation.z(), 0, 0, 1);
    m.rotate(rotation.y(), 0, 1, 0);
    m.rotate(rotation.x(), 1, 0, 0);
    m.scale(scale);
    return m;
}

bool SceneObject::hasTransform() const
{
    return !position.isNull() || !rotation.isNull() || scale != QVector3D(1, 1, 1);
}

void SceneObject::localBounds(QVector3D& min, QVector3D& max) const
{
    if (const BuiltinMesh* m = PresentationScene::findMesh(mesh)) {
        min = -m->halfExtents;
        max = m->halfExtents;
        min.setY(m->bottom);
        return;
    }
    if (auto model = AssetStore::instance().model(AssetStore::idFromRef(mesh))) {
        min = model->boundsMin;
        max = model->boundsMax;
        return;
    }
    // Shown as the sphere.
    min = QVector3D(-2, -2, -2);
    max = QVector3D(2, 2, 2);
}

float SceneObject::bottom() const
{
    QVector3D min, max;
    localBounds(min, max);
    const BuiltinMesh* m = PresentationScene::findMesh(mesh);
    const bool down = m ? m->displacedDown : true;
    const float displacement = down ? qMax(0.0f, heightScale) : 0.0f;
    if (!hasTransform())
        return min.y() - displacement;
    const QMatrix4x4 world = matrix();
    float lowest = std::numeric_limits<float>::max();
    for (int i = 0; i < 8; ++i) {
        const QVector3D corner(i & 1 ? max.x() : min.x(), i & 2 ? max.y() : min.y(),
                               i & 4 ? max.z() : min.z());
        lowest = qMin(lowest, world.map(corner).y());
    }
    const float s = qMax(std::abs(scale.x()), qMax(std::abs(scale.y()), std::abs(scale.z())));
    return lowest - displacement * s;
}

QJsonObject SceneObject::toJson() const
{
    QJsonObject object = extra;
    object.insert("id", id);
    object.insert("name", name);
    object.insert("mesh", mesh);
    QJsonObject transform = object.value("transform").toObject();
    transform.insert("t", vec3(position));
    transform.insert("r", vec3(rotation));
    transform.insert("s", vec3(scale));
    object.insert("transform", transform);
    QJsonObject material = object.value("material").toObject();
    material.insert("texture", texture.isEmpty() ? QJsonValue() : QJsonValue(texture));
    QJsonObject channelJson;
    for (const auto& slot : materialSlots()) {
        const QString channel = channelFor(slot);
        channelJson.insert(slot, channel.isEmpty() ? QJsonValue() : QJsonValue(channel));
    }
    material.insert("channels", channelJson);
    material.insert("tiling", QJsonArray{double(tiling.x()), double(tiling.y())});
    material.insert("heightScale", double(heightScale));
    object.insert("material", material);
    object.insert("castShadows", castShadows);
    object.insert("receiveShadows", receiveShadows);
    object.insert("visible", visible);
    return object;
}

SceneObject SceneObject::fromJson(const QJsonObject& object)
{
    SceneObject o;
    o.extra = object;
    o.id = object.value("id").toString(o.id);
    o.name = object.value("name").toString(o.name);
    o.mesh = object.value("mesh").toString(o.mesh);
    const QJsonObject transform = object.value("transform").toObject();
    o.position = toVec3(transform.value("t"), o.position);
    o.rotation = toVec3(transform.value("r"), o.rotation);
    o.scale = toVec3(transform.value("s"), o.scale);
    const QJsonObject material = object.value("material").toObject();
    o.texture = material.value("texture").toString();
    const QJsonObject channelJson = material.value("channels").toObject();
    for (const auto& slot : materialSlots()) {
        if (!channelJson.contains(slot))
            continue;
        const QString channel = channelJson.value(slot).toString();
        if (channel != slot)
            o.channels.insert(slot, channel);
    }
    const QJsonArray tiling = material.value("tiling").toArray();
    if (tiling.size() == 2)
        o.tiling = QVector2D(qBound(0.01f, float(tiling[0].toDouble(1)), 100.0f),
                             qBound(0.01f, float(tiling[1].toDouble(1)), 100.0f));
    o.heightScale = number(material, "heightScale", o.heightScale);
    o.castShadows = object.value("castShadows").toBool(true);
    o.receiveShadows = object.value("receiveShadows").toBool(true);
    o.visible = object.value("visible").toBool(true);
    return o;
}

// --- scene ------------------------------------------------------------------

QJsonObject PresentationScene::toJson() const
{
    QJsonObject o = extra;
    o.insert("version", 1);
    o.insert("name", name);

    QJsonArray objectArray;
    for (const auto& object : objects)
        objectArray.append(object.toJson());
    if (hasFloor) {
        SceneFloor written = floor;
        // Saved where it's drawn, so other readers needn't snap.
        written.height = floorHeight();
        objectArray.append(written.toJson());
    }
    for (const auto& more : moreCatchers)
        objectArray.append(more);
    o.insert("objects", objectArray);

    QJsonArray lightArray;
    for (const auto& l : lights)
        lightArray.append(l.toJson());
    o.insert("lights", lightArray);

    QJsonObject env = o.value("environment").toObject();
    env.insert("source", environment);
    env.insert("rotation", double(environmentRotation));
    env.insert("intensity", double(view.environmentIntensity));
    env.insert("lighting", view.environmentLighting);
    QJsonObject bg = env.value("background").toObject();
    bg.insert("mode", backgroundName(view.background));
    bg.insert("blur", double(view.backgroundBlur));
    bg.insert("color", color3(view.backgroundColor));
    bg.insert("gradient", QJsonArray{color3(view.gradientTop), color3(view.gradientBottom)});
    env.insert("background", bg);
    o.insert("environment", env);

    QJsonObject cameraJson = o.value("camera").toObject();
    QJsonArray cameraArray;
    for (const auto& c : cameras)
        cameraArray.append(c.toJson());
    cameraJson.insert("active", camera().id);
    cameraJson.insert("cameras", cameraArray);
    o.insert("camera", cameraJson);

    QJsonObject post = o.value("post").toObject();
    post.insert("tonemapper", tonemapperName(view.tonemapper));
    post.insert("exposure", double(view.exposure));
    post.insert("vignette", double(view.vignette));
    post.insert("sharpen", double(view.sharpen));
    o.insert("post", post);

    QJsonObject renderJson = o.value("render").toObject();
    renderJson.insert("width", render.width);
    renderJson.insert("height", render.height);
    renderJson.insert("supersampling", supersampling);
    renderJson.insert("transparentBackground", render.transparentBackground);
    renderJson.insert("format", render.format);
    renderJson.insert("bitDepth", render.bitDepth);
    renderJson.insert("frameGuide", render.frameGuide);
    renderJson.insert("msaa", view.msaaSamples);
    o.insert("render", renderJson);
    return o;
}

PresentationScene PresentationScene::fromJson(const QJsonObject& json)
{
    PresentationScene s;
    s.extra = json;
    s.name = json.value("name").toString(QStringLiteral("Scene"));

    if (json.contains("objects")) {
        s.objects.clear();
        for (const auto& value : json.value("objects").toArray()) {
            const QJsonObject object = value.toObject();
            if (SceneFloor::isFloor(object)) {
                // The first shadow catcher is the floor.
                if (!s.hasFloor) {
                    s.hasFloor = true;
                    s.floor = SceneFloor::fromJson(object);
                }
                else {
                    s.moreCatchers.append(object);
                }
                continue;
            }
            if (s.objects.size() < MaxObjects)
                s.objects.append(SceneObject::fromJson(object));
        }
    }

    for (const auto& l : json.value("lights").toArray())
        if (s.lights.size() < MaxLights)
            s.lights.append(SceneLight::fromJson(l.toObject()));

    const QJsonObject env = json.value("environment").toObject();
    s.environment = env.value("source").toString(s.environment);
    s.environmentRotation = number(env, "rotation", s.environmentRotation);
    s.view.environmentIntensity = number(env, "intensity", s.view.environmentIntensity);
    s.view.environmentLighting = env.value("lighting").toBool(true);
    const QJsonObject bg = env.value("background").toObject();
    s.view.background = backgroundFromName(bg.value("mode").toString(), s.view.background);
    s.view.backgroundBlur = number(bg, "blur", s.view.backgroundBlur);
    s.view.backgroundColor = toColor(bg.value("color"), s.view.backgroundColor);
    const QJsonArray gradient = bg.value("gradient").toArray();
    if (gradient.size() == 2) {
        s.view.gradientTop = toColor(gradient[0], s.view.gradientTop);
        s.view.gradientBottom = toColor(gradient[1], s.view.gradientBottom);
    }

    const QJsonObject cameraJson = json.value("camera").toObject();
    const QJsonArray cameraArray = cameraJson.value("cameras").toArray();
    if (!cameraArray.isEmpty()) {
        s.cameras.clear();
        for (const auto& value : cameraArray)
            s.cameras.append(SceneCamera::fromJson(value.toObject()));
        const QString active = cameraJson.value("active").toString();
        s.activeCamera = 0;
        for (int i = 0; i < s.cameras.size(); ++i)
            if (s.cameras[i].id == active)
                s.activeCamera = i;
    }

    const QJsonObject post = json.value("post").toObject();
    s.view.tonemapper = tonemapperFromName(post.value("tonemapper").toString(), s.view.tonemapper);
    s.view.exposure = number(post, "exposure", s.view.exposure);
    s.view.vignette = qBound(0.0f, float(number(post, "vignette", s.view.vignette)), 1.0f);
    s.view.sharpen = qBound(0.0f, float(number(post, "sharpen", s.view.sharpen)), 1.0f);

    const QJsonObject render = json.value("render").toObject();
    s.supersampling = qBound(1, render.value("supersampling").toInt(s.supersampling), 4);
    s.view.msaaSamples = qBound(0, render.value("msaa").toInt(s.view.msaaSamples), 16);
    s.render.width = qBound(16, render.value("width").toInt(s.render.width), SceneRender::MaxSize);
    s.render.height =
        qBound(16, render.value("height").toInt(s.render.height), SceneRender::MaxSize);
    s.render.transparentBackground = render.value("transparentBackground").toBool(false);
    s.render.format =
        render.value("format").toString() == QLatin1String("jpg") ? QStringLiteral("jpg")
                                                                   : QStringLiteral("png");
    s.render.bitDepth = render.value("bitDepth").toInt(8) == 16 ? 16 : 8;
    s.render.frameGuide = render.value("frameGuide").toBool(false);
    return s;
}

bool PresentationScene::operator==(const PresentationScene& o) const
{
    return id == o.id && implicit == o.implicit && toJson() == o.toJson();
}

float PresentationScene::floorHeight() const
{
    if (!floor.snapToObject)
        return floor.height;
    float bottom = std::numeric_limits<float>::max();
    for (const auto& object : objects)
        if (object.visible)
            bottom = qMin(bottom, object.bottom());
    if (bottom == std::numeric_limits<float>::max())
        return floor.height;
    // A hair under the bounds, so it doesn't fight a flat bottom for depth.
    return bottom - 0.005f;
}

int PresentationScene::objectIndex(const QString& id) const
{
    for (int i = 0; i < objects.size(); ++i)
        if (objects[i].id == id)
            return i;
    return -1;
}

const SceneObject* PresentationScene::object(const QString& id) const
{
    const int i = objectIndex(id);
    return i >= 0 ? &objects[i] : nullptr;
}

SceneObject* PresentationScene::object(const QString& id)
{
    const int i = objectIndex(id);
    return i >= 0 ? &objects[i] : nullptr;
}

QString PresentationScene::uniqueId(const QString& prefix) const
{
    QSet<QString> used;
    for (const auto& o : objects)
        used.insert(o.id);
    for (const auto& l : lights)
        used.insert(l.id);
    for (const auto& c : cameras)
        used.insert(c.id);
    used.insert(floor.id);
    for (int n = 1;; ++n) {
        const QString id = prefix + QString::number(n);
        if (!used.contains(id))
            return id;
    }
}

QStringList PresentationScene::textureIds() const
{
    QStringList ids;
    for (const auto& o : objects)
        if (!ids.contains(o.texture))
            ids.append(o.texture);
    return ids;
}

int PresentationScene::shadowCasterCount() const
{
    int count = 0;
    for (const auto& l : lights)
        count += l.visible && l.castsShadow();
    return count;
}

PresentationScene PresentationScene::preview()
{
    PresentationScene s;
    s.name = QStringLiteral("Preview");
    s.implicit = true;
    return s;
}

PresentationScene PresentationScene::defaultStudio()
{
    PresentationScene s;
    s.name = QStringLiteral("Studio");
    s.view.background = ViewSettings::Background::Blurred;
    s.view.backgroundBlur = 0.4f;
    s.view.environmentIntensity = 0.6f;
    s.camera().fov = 35.0f;
    s.camera().distance = 11.0f;
    s.camera().pitch = 12.0f;
    s.camera().yaw = -20.0f;

    SceneLight key;
    key.id = QStringLiteral("l1");
    key.name = QStringLiteral("Key");
    key.color = QVector3D(1.0f, 0.95f, 0.88f);
    key.intensity = 2.2f;
    key.setAngles(-40.0f, 40.0f);
    // A soft key shadow onto the floor (spec §C7).
    key.shadow.enabled = true;
    key.shadow.softness = 2.5f;

    SceneLight fill;
    fill.id = QStringLiteral("l2");
    fill.name = QStringLiteral("Fill");
    fill.color = QVector3D(0.8f, 0.88f, 1.0f);
    fill.intensity = 0.6f;
    fill.setAngles(55.0f, 15.0f);

    SceneLight rim;
    rim.id = QStringLiteral("l3");
    rim.name = QStringLiteral("Rim");
    rim.intensity = 1.6f;
    rim.setAngles(160.0f, 30.0f);

    s.lights = {key, fill, rim};

    s.hasFloor = true;
    s.floor.snapToObject = true;
    s.floor.opacity = 0.85f;
    return s;
}

PresentationScene PresentationScene::productOnWhite()
{
    PresentationScene s;
    s.name = QStringLiteral("Product");
    s.view.background = ViewSettings::Background::Gradient;
    s.view.gradientTop = QColor(252, 252, 252);
    s.view.gradientBottom = QColor(226, 226, 230);
    s.view.environmentIntensity = 0.7f;
    s.camera().fov = 30.0f;
    s.camera().distance = 12.0f;
    s.camera().pitch = 18.0f;
    s.camera().yaw = -25.0f;

    // Large and soft: a wide cone from high above, slightly in front.
    SceneLight top;
    top.id = QStringLiteral("l1");
    top.name = QStringLiteral("Overhead");
    top.type = SceneLight::Type::Spot;
    top.position = QVector3D(0.0f, 7.0f, -1.5f);
    top.target = QVector3D(0.0f, 0.0f, 0.0f);
    top.innerAngle = 30.0f;
    top.outerAngle = 55.0f;
    top.color = QVector3D(1.0f, 0.98f, 0.96f);
    top.intensity = 110.0f;
    top.shadow.enabled = true;
    top.shadow.softness = 6.0f;
    s.lights = {top};

    s.hasFloor = true;
    s.floor.snapToObject = true;
    s.floor.opacity = 0.55f;

    s.render.transparentBackground = true;
    return s;
}

PresentationScene PresentationScene::darkDramatic()
{
    PresentationScene s;
    s.name = QStringLiteral("Dramatic");
    s.view.background = ViewSettings::Background::Gradient;
    s.view.gradientTop = QColor(30, 30, 36);
    s.view.gradientBottom = QColor(6, 6, 8);
    s.view.environmentLighting = false;
    s.view.vignette = 0.4f;
    s.camera().fov = 35.0f;
    s.camera().distance = 11.0f;
    s.camera().pitch = 8.0f;
    s.camera().yaw = -15.0f;

    // Behind the object (the default camera is at -Z), up and to the side,
    // so it draws a bright edge; a hard shadow falls towards the camera.
    SceneLight rim;
    rim.id = QStringLiteral("l1");
    rim.name = QStringLiteral("Rim");
    rim.type = SceneLight::Type::Spot;
    rim.position = QVector3D(-4.0f, 2.5f, 3.0f);
    rim.target = QVector3D(0.0f, 0.0f, 0.0f);
    rim.innerAngle = 18.0f;
    rim.outerAngle = 28.0f;
    rim.color = QVector3D(1.0f, 0.93f, 0.85f);
    rim.intensity = 160.0f;
    rim.shadow.enabled = true;
    rim.shadow.softness = 0.5f;
    s.lights = {rim};

    s.hasFloor = true;
    s.floor.snapToObject = true;
    s.floor.opacity = 0.9f;
    return s;
}

PresentationScene PresentationScene::outdoorDaylight(const QByteArray& hdr)
{
    PresentationScene s;
    s.name = QStringLiteral("Outdoor");
    s.environment = QString::fromLatin1(OutdoorEnvironment);
    const BuiltinEnvironment* env = findEnvironment(s.environment);
    s.environmentRotation = env ? env->rotation : 0.0f;
    s.view.background = ViewSettings::Background::Blurred;
    s.view.backgroundBlur = 0.15f;
    s.view.environmentIntensity = 0.8f;
    s.camera().fov = 35.0f;
    s.camera().distance = 11.0f;
    s.camera().pitch = 12.0f;
    s.camera().yaw = -20.0f;

    SceneLight sun;
    sun.id = QStringLiteral("l1");
    sun.name = QStringLiteral("Sun");
    sun.color = QVector3D(1.0f, 0.95f, 0.86f);
    sun.intensity = 3.0f;
    sun.shadow.enabled = true;
    sun.shadow.softness = 1.0f;

    QByteArray bytes = hdr;
    if (bytes.isEmpty() && env) {
        QFile file(env->resourcePath);
        if (file.open(QFile::ReadOnly))
            bytes = file.readAll();
    }
    const QVector3D spot = brightestPanoramaDirection(bytes);
    if (!spot.isNull()) {
        // Light travels from the spot, as the panorama is turned in the scene.
        sun.direction = -rotatePanoramaDirection(spot, s.environmentRotation);
        // Shadows need it above the horizon (an overcast sky can peak low).
        if (sun.elevation() < 10.0f)
            sun.setAngles(sun.azimuth(), 10.0f);
    } else {
        sun.setAngles(-40.0f, 45.0f);
    }
    s.lights = {sun};

    s.hasFloor = true;
    s.floor.snapToObject = true;
    s.floor.opacity = 0.8f;
    return s;
}

QByteArray PresentationScene::coverFromRender(const QImage& render)
{
    if (render.isNull())
        return QByteArray();
    QImage image = render.convertToFormat(render.hasAlphaChannel() ? QImage::Format_RGBA8888
                                                                   : QImage::Format_RGB888);
    if (image.width() > CoverMaxSize || image.height() > CoverMaxSize)
        image = image.scaled(CoverMaxSize, CoverMaxSize, Qt::KeepAspectRatio,
                             Qt::SmoothTransformation);
    QByteArray png;
    QBuffer buffer(&png);
    buffer.open(QIODevice::WriteOnly);
    image.save(&buffer, "PNG");
    return png;
}

const QList<BuiltinEnvironment>& PresentationScene::builtinEnvironments()
{
    // Rotations: see View3DWidget's history; each turns the sky's bright
    // arc behind and to the left of the default camera, as a key light.
    static const QList<BuiltinEnvironment> list = {
        {"builtin:docklands_01", "Docklands 01", ":env/docklands_01_1k.hdr", -100.0f},
        {"builtin:golden_bay", "Golden Bay", ":env/golden_bay_1k.hdr", -85.0f},
        {"builtin:little_paris_eiffel_tower", "Little Paris Eiffel Tower",
         ":env/little_paris_eiffel_tower_1k.hdr", -95.0f},
        {"builtin:sepulchral_chapel_basement", "Sepulchral Chapel Basement",
         ":env/sepulchral_chapel_basement_1k.hdr", 25.0f},
        {"builtin:st_peters_square_night", "St Peters Square Night",
         ":env/st_peters_square_night_1k.hdr", -95.0f},
        {"builtin:stadium_01", "Stadium 01", ":env/stadium_01_1k.hdr", -120.0f},
        {"builtin:studio_kontrast_03", "Studio Kontrast 03", ":env/studio_kontrast_03_1k.hdr",
         100.0f},
        {"builtin:sunny_rose_garden", "Sunny Rose Garden", ":env/sunny_rose_garden_1k.hdr",
         -95.0f},
        {"builtin:university_workshop", "University Workshop",
         ":env/university_workshop_1k.hdr", 140.0f},
        {"builtin:winter_river", "Winter River", ":env/winter_river_1k.hdr", -100.0f}};
    return list;
}

const BuiltinEnvironment* PresentationScene::findEnvironment(const QString& id)
{
    for (const auto& env : builtinEnvironments())
        if (env.id == id)
            return &env;
    return nullptr;
}

const QList<BuiltinMesh>& PresentationScene::builtinMeshes()
{
    static const QList<BuiltinMesh> list = {
        {"builtin:sphere", "Sphere", "sphere", -2.0f, true, {2, 2, 2}},
        {"builtin:cube", "Cube", "cube", -1.0f, true, {1, 1, 1}},
        {"builtin:cylinder", "Cylinder", "cylinder", -1.0f, true, {1, 1, 1}},
        {"builtin:cubesphere", "CubeSphere", "cubesphere", -2.0f, true, {2, 2, 2}},
        {"builtin:plane_xy", "Plane (XY)", "plane_xy", -2.0f, false, {2, 2, 0}},
        {"builtin:plane_yz", "Plane (YZ)", "plane_yz", -2.0f, false, {0, 2, 2}},
        // Displacement lifts it; the floor sits just under the flat plane.
        {"builtin:plane_xz", "Plane (XZ)", "plane_xz", -0.015f, false, {2, 0, 2}}};
    return list;
}

const BuiltinMesh* PresentationScene::findMesh(const QString& id)
{
    for (const auto& mesh : builtinMeshes())
        if (mesh.id == id)
            return &mesh;
    return nullptr;
}
