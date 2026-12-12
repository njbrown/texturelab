#pragma once

// Presentation scenes (spec Part C, §C3): what the 3D view shows and how.
// A document holds a list of them, saved as <id>.scene.json in a .tlab; the
// 3D view renders the active one in every layout.
//
// This is the C-1 subset: one object, directional and point lights (no
// shadows yet), an environment with a background mode, an orbit camera and
// post settings. Keys this version doesn't know are kept and written back.

#include "viewsettings.h"

#include <QColor>
#include <QJsonArray>
#include <QJsonObject>
#include <QList>
#include <QSharedPointer>
#include <QString>
#include <QVector3D>

struct SceneLight {
    enum class Type { Directional, Point };

    QString id;
    QString name;
    Type type = Type::Directional;
    // Linear RGB.
    QVector3D color = {1, 1, 1};
    float intensity = 1.0f;
    // Directional: the way the light travels (from the light into the scene).
    QVector3D direction = {0, -1, 0};
    // Point.
    QVector3D position = {0, 2, 0};
    float range = 0.0f; // 0: unlimited
    bool visible = true;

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
    // Objects after the first, kept as read (multiple objects are C-3).
    QJsonArray moreObjects;

    QList<SceneLight> lights;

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
