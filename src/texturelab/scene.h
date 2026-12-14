#pragma once

// Presentation scenes (spec Part C, §C3): what the 3D view shows and how.
// A document holds a list of them, saved as <id>.scene.json in a .tlab; the
// 3D view renders the active one in every layout.
//
// Objects (up to 64, C-3), an optional shadow-catcher floor, directional,
// spot and point lights with shadows (C-2), an environment with a background
// mode, orbit cameras (bookmarks), post and render settings. Keys this
// version doesn't know are kept and written back.

#include "viewsettings.h"

#include <QColor>
#include <QJsonArray>
#include <QJsonObject>
#include <QList>
#include <QMap>
#include <QMatrix4x4>
#include <QVector2D>
#include <QSharedPointer>
#include <QString>
#include <QVector3D>

// A light's shadow map settings (spec §C3 "shadow").
struct SceneShadow {
    bool enabled = false;
    int resolution = 2048; // 256..2048, the WebGL2 baseline
    float softness = 1.5f; // filter radius in texels
    float bias = 0.0005f;

    bool operator==(const SceneShadow& o) const
    {
        return enabled == o.enabled && resolution == o.resolution && softness == o.softness &&
               bias == o.bias;
    }
};

struct SceneLight {
    enum class Type { Directional, Point, Spot };

    QString id;
    QString name;
    Type type = Type::Directional;
    // Linear RGB.
    QVector3D color = {1, 1, 1};
    float intensity = 1.0f;
    // Directional: the way the light travels (from the light into the scene).
    QVector3D direction = {0, -1, 0};
    // Point and spot.
    QVector3D position = {0, 2, 0};
    float range = 0.0f; // 0: unlimited
    // Spot: what it points at, and its cone in degrees from the axis.
    QVector3D target = {0, 0, 0};
    float innerAngle = 20.0f;
    float outerAngle = 35.0f;
    // Point lights use a depth cube map.
    SceneShadow shadow;
    bool visible = true;

    // The way a directional or spot light travels.
    QVector3D aimDirection() const;
    bool castsShadow() const { return shadow.enabled; }

    QJsonObject extra; // keys this version doesn't know

    // Directional only: where the light comes from, in degrees. Azimuth 0 is
    // in front of the default camera (-Z), increasing to the right;
    // elevation 90 is straight above.
    float azimuth() const;
    float elevation() const;
    void setAngles(float azimuthDegrees, float elevationDegrees);

    QJsonObject toJson() const;
    static SceneLight fromJson(const QJsonObject& json);
    bool operator==(const SceneLight& o) const;
    bool operator!=(const SceneLight& o) const { return !(*this == o); }
};

// A camera (bookmark): the view through it, which orbiting the 3D view
// moves unless it's locked.
struct SceneCamera {
    QString id = QStringLiteral("c1");
    QString name = QStringLiteral("Default");
    // Orbit around `target`: yaw and pitch in degrees, at `distance`.
    float yaw = 0.0f;
    float pitch = 0.0f;
    float distance = 7.0f;
    QVector3D target = {0, 0, 0};
    float fov = 45.0f; // vertical, degrees
    // Orbiting, panning and zooming leave it alone.
    bool locked = false;
    QJsonObject extra;

    QVector3D position() const;
    // Sets yaw, pitch and distance from an eye position.
    void lookFrom(const QVector3D& position);
    // The same view (id, name and lock aside).
    bool sameView(const SceneCamera& o) const;

    QJsonObject toJson() const;
    static SceneCamera fromJson(const QJsonObject& json);
    bool operator==(const SceneCamera& o) const;
    bool operator!=(const SceneCamera& o) const { return !(*this == o); }
};

// A built-in HDRI ("builtin:studio_kontrast_03").
struct BuiltinEnvironment {
    QString id;
    QString displayName;
    QString resourcePath;
    // The yaw that turns its bright side towards the default camera.
    float rotation;
};

// A built-in mesh ("builtin:sphere").
struct BuiltinMesh {
    QString id;
    QString displayName;
    // What Viewer3D::setModel() takes.
    QString modelType;
    // Its lowest point, and whether displacement pushes that lower (the
    // normal there points down), for snapping a floor under it.
    float bottom = -2.0f;
    bool displacedDown = true;
    // Half its size on each axis, about the origin.
    QVector3D halfExtents = {2, 2, 2};
};

// One object of a scene (spec §C3 "objects"): a mesh with a texture's
// channels on it.
struct SceneObject {
    QString id = QStringLiteral("o1");
    QString name = QStringLiteral("Object");
    // "builtin:sphere", or "asset:sha256:…" for an embedded model.
    QString mesh = QStringLiteral("builtin:sphere");
    // The texture on it, by id; "" follows the texture being edited.
    QString texture;
    // Material slot ("albedo", …) -> the texture's channel that feeds it,
    // "" for none. A slot that isn't listed takes the channel of its name.
    QMap<QString, QString> channels;

    QVector3D position = {0, 0, 0};
    QVector3D rotation = {0, 0, 0}; // degrees, about X, Y then Z
    QVector3D scale = {1, 1, 1};
    QVector2D tiling = {1, 1};
    float heightScale = 0.1f;
    bool castShadows = true;
    bool receiveShadows = true;
    bool visible = true;
    QJsonObject extra; // keys this version doesn't know

    // The material slots, in order: albedo, normal, metalness, roughness,
    // height, ao, alpha.
    static const QStringList& materialSlots();
    // The channel feeding a slot ("" for none).
    QString channelFor(const QString& slot) const { return channels.value(slot, slot); }

    QMatrix4x4 matrix() const;
    bool hasTransform() const;
    // Its mesh's bounds before the transform (built-in or embedded).
    void localBounds(QVector3D& min, QVector3D& max) const;
    // The lowest point of its (displaced) mesh in the scene.
    float bottom() const;

    QJsonObject toJson() const;
    static SceneObject fromJson(const QJsonObject& json);
    bool operator==(const SceneObject& o) const { return toJson() == o.toJson(); }
    bool operator!=(const SceneObject& o) const { return !(*this == o); }
};

// The Render panel's settings (spec §C5.4).
struct SceneRender {
    int width = 1920;
    int height = 1080;
    bool transparentBackground = false;
    QString format = QStringLiteral("png"); // png or jpg
    int bitDepth = 8;                       // png: 8 or 16
    // The 3D view shows the render's aspect ratio, the rest dimmed.
    bool frameGuide = false;

    static constexpr int MaxSize = 4096;
    bool operator==(const SceneRender& o) const
    {
        return width == o.width && height == o.height &&
               transparentBackground == o.transparentBackground && format == o.format &&
               bitDepth == o.bitDepth && frameGuide == o.frameGuide;
    }
    bool operator!=(const SceneRender& o) const { return !(*this == o); }
};

// A shadow catcher (spec §C3): an invisible plane that only shows the
// shadows falling on it. Saved as an "objects" entry with
// material.shadowCatcher.
struct SceneFloor {
    QString id = QStringLiteral("floor");
    QString name = QStringLiteral("Floor");
    // Snap: stays just under the object's bounds, whatever its mesh and
    // height scale. Off: at `height`.
    bool snapToObject = true;
    float height = -2.0f;
    float size = 12.0f;
    // How dark a full shadow is.
    float opacity = 1.0f;
    bool visible = true;
    QJsonObject extra;

    QJsonObject toJson() const;
    static SceneFloor fromJson(const QJsonObject& json);
    static bool isFloor(const QJsonObject& object);
};

struct PresentationScene {
    QString id;   // "scn_…", unique in the document
    QString name;

    // Not saved until edited: the Preview scene a document gets when it has
    // none, which looks like the 3D view always did.
    bool implicit = false;

    // --- objects -----------------------------------------------------------
    QList<SceneObject> objects{SceneObject()};
    static constexpr int MaxObjects = 64;
    int objectIndex(const QString& id) const;
    const SceneObject* object(const QString& id) const;
    SceneObject* object(const QString& id);
    // An id no object, light or camera has yet, from `prefix`.
    QString uniqueId(const QString& prefix) const;
    // The ids of the textures objects show ("" for the edited one).
    QStringList textureIds() const;
    // Shadow catchers after the first, kept as read.
    QJsonArray moreCatchers;

    // The shadow catcher, if the scene has one.
    bool hasFloor = false;
    SceneFloor floor;
    // Where the floor is: snapped under the visible objects, or as set.
    float floorHeight() const;

    QList<SceneLight> lights;
    // Spec §C3 limits.
    static constexpr int MaxLights = 8;
    static constexpr int MaxShadowCasters = 4;
    int shadowCasterCount() const;

    // --- environment, background and post --------------------------------
    QString environment = QStringLiteral("builtin:studio_kontrast_03");
    float environmentRotation = 100.0f;
    // Background, intensity, lighting, exposure, tonemapper.
    ViewSettings view;

    // At least one; the 3D view looks through the active one.
    QList<SceneCamera> cameras{SceneCamera()};
    int activeCamera = 0;
    SceneCamera& camera() { return cameras[qBound(0, activeCamera, int(cameras.size()) - 1)]; }
    const SceneCamera& camera() const
    {
        return cameras[qBound(0, activeCamera, int(cameras.size()) - 1)];
    }

    // Captures and renders: drawn at this many times the size, then
    // downsampled.
    int supersampling = 2;
    SceneRender render;

    QJsonObject extra; // top-level keys this version doesn't know
    // Its manifest "scenes" entry keys other than id/name/path.
    QJsonObject manifestEntry;

    QJsonObject toJson() const;
    // Reads what toJson() writes, keeping unknown keys. Missing values take
    // the defaults above.
    static PresentationScene fromJson(const QJsonObject& json);

    bool operator==(const PresentationScene& o) const;
    bool operator!=(const PresentationScene& o) const { return !(*this == o); }

    // --- templates (spec §C7) -------------------------------------------

    // The 3D view as it always looked: the studio HDRI, sharp, no lights.
    static PresentationScene preview();
    // A blurred studio background at lower intensity, with a warm key, a
    // cool fill and a rim light.
    static PresentationScene defaultStudio();
    // A white gradient, one large soft spot from overhead and a catcher
    // floor with a soft contact shadow; renders on transparent by default.
    static PresentationScene productOnWhite();
    // Lights only (no image based lighting): a hard rim spot from behind
    // against a dark gradient, with a vignette.
    static PresentationScene darkDramatic();
    // An outdoor HDRI with a sun lined up with its brightest spot. `hdr` is
    // the panorama's file; empty reads the built-in one. If it can't be
    // decoded the sun keeps a fixed afternoon angle.
    static PresentationScene outdoorDaylight(const QByteArray& hdr = QByteArray());
    static constexpr const char* OutdoorEnvironment = "builtin:sunny_rose_garden";

    // A render as a gallery cover (<sceneId>.render.png): an 8-bit PNG,
    // alpha kept, scaled down to fit CoverMaxSize on its longer side.
    static constexpr int CoverMaxSize = 1600;
    static QByteArray coverFromRender(const QImage& render);

    static const QList<BuiltinEnvironment>& builtinEnvironments();
    static const BuiltinEnvironment* findEnvironment(const QString& id);
    static const QList<BuiltinMesh>& builtinMeshes();
    static const BuiltinMesh* findMesh(const QString& id);
};

typedef QSharedPointer<PresentationScene> ScenePtr;
