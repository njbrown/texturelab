#pragma once

// Presentation scenes (spec Part C, §C3): what the 3D view shows and how.
// A document holds a list of them, saved as <id>.scene.json in a .tlab; the
// 3D view renders the active one in every layout.
//
// One object, an optional shadow-catcher floor, directional, spot and point
// lights with shadows (C-2), an environment with a background mode, an orbit
// camera and post settings. Keys this version doesn't know are kept and
// written back.

#include "viewsettings.h"

#include <QColor>
#include <QJsonArray>
#include <QJsonObject>
#include <QList>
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
    // Point lights cast none yet (cube maps are C-4).
    SceneShadow shadow;
    bool visible = true;

    // The way a directional or spot light travels.
    QVector3D aimDirection() const;
    bool castsShadow() const { return shadow.enabled && type != Type::Point; }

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

struct SceneCamera {
    // Orbit around `target`: yaw and pitch in degrees, at `distance`.
    float yaw = 0.0f;
    float pitch = 0.0f;
    float distance = 7.0f;
    QVector3D target = {0, 0, 0};
    float fov = 45.0f; // vertical, degrees

    QVector3D position() const;
    // Sets yaw, pitch and distance from an eye position.
    void lookFrom(const QVector3D& position);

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

    // --- the object (one in C-1) -----------------------------------------
    QString objectId = QStringLiteral("o1");
    QString objectName = QStringLiteral("Object");
    QString mesh = QStringLiteral("builtin:sphere");
    // The texture on it, by id; "" follows the texture being edited.
    QString texture;
    float heightScale = 0.1f;
    bool objectVisible = true;
    QJsonObject objectExtra;
    // Objects after the first and the floor, kept as read (multiple objects
    // are C-3).
    QJsonArray moreObjects;

    // The shadow catcher, if the scene has one.
    bool hasFloor = false;
    SceneFloor floor;
    // Where the floor is: snapped under the object, or as set.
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

    SceneCamera camera;

    // Captures: drawn at this many times the size, then downsampled.
    int supersampling = 2;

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

    static const QList<BuiltinEnvironment>& builtinEnvironments();
    static const BuiltinEnvironment* findEnvironment(const QString& id);
    static const QList<BuiltinMesh>& builtinMeshes();
    static const BuiltinMesh* findMesh(const QString& id);
};

typedef QSharedPointer<PresentationScene> ScenePtr;
