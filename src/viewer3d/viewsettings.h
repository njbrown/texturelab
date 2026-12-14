#pragma once

#include <QColor>
#include <QString>
#include <QVector3D>

// A light's shadow map (spec §C4): directional lights get an orthographic
// map fitted to the scene, spots a perspective one, point lights a depth
// cube map (faces half the resolution).
struct ViewShadow {
    bool enabled = false;
    int resolution = 2048; // clamped to 2048, the WebGL2 baseline
    // Filter radius in texels.
    float softness = 1.5f;
    // Depth bias, scaled up on surfaces at a grazing angle to the light.
    float bias = 0.0005f;

    bool operator==(const ViewShadow& o) const
    {
        return enabled == o.enabled && resolution == o.resolution && softness == o.softness &&
               bias == o.bias;
    }
};

// A punctual light, as the PBR shader takes it (KHR_lights_punctual).
struct ViewLight {
    enum class Type { Directional = 0, Point = 1, Spot = 2 };
    Type type = Type::Directional;
    QVector3D direction = {0, -1, 0}; // directional, spot: the way it travels
    QVector3D position;               // point, spot
    QVector3D color = {1, 1, 1};      // linear
    float intensity = 1.0f;
    float range = 0.0f; // point, spot: 0 is unlimited
    // Spot cone, full intensity inside inner, none outside outer. Degrees
    // from the axis.
    float innerAngle = 20.0f;
    float outerAngle = 35.0f;
    ViewShadow shadow;

    bool castsShadow() const { return shadow.enabled; }
    bool operator==(const ViewLight& o) const
    {
        return type == o.type && direction == o.direction && position == o.position &&
               color == o.color && intensity == o.intensity && range == o.range &&
               innerAngle == o.innerAngle && outerAngle == o.outerAngle && shadow == o.shadow;
    }
};

// A shadow catcher floor (spec §C3): invisible, but darkened where shadows
// fall. On a transparent background the shadow becomes alpha.
struct ViewFloor {
    bool enabled = false;
    float height = -2.0f; // world Y
    float size = 12.0f;   // side, centred under the origin
    float opacity = 1.0f; // how dark a full shadow is

    bool operator==(const ViewFloor& o) const
    {
        return enabled == o.enabled && height == o.height && size == o.size &&
               opacity == o.opacity;
    }
};

// How the 3D view looks: background, environment and post settings (spec
// §C3 "environment" and "post"). Plain data; Viewer3D renders whatever it's
// given, and the app owns where it's stored.
struct ViewSettings {
    enum class Background {
        Hdri,       // the environment, sharp
        Blurred,    // the environment, from a prefiltered mip
        Color,      // a flat colour
        Gradient,   // a vertical gradient, top to bottom
        Transparent // alpha 0 behind the model (shown as a checkerboard)
    };
    enum class Tonemapper { Aces, Neutral, None };

    Background background = Background::Hdri;
    // 0 sharp .. 1 the blurriest mip. Only for Blurred.
    float backgroundBlur = 0.4f;
    // Display (sRGB) colours: what you pick is what you get, since flat
    // backgrounds are composited after tonemapping.
    QColor backgroundColor = QColor(38, 38, 42);
    QColor gradientTop = QColor(72, 72, 78);
    QColor gradientBottom = QColor(20, 20, 22);

    // Scales both the image based lighting and an environment background.
    float environmentIntensity = 1.0f;
    // Off: the environment no longer lights the model (lights only).
    bool environmentLighting = true;

    // In stops (EV): the image is multiplied by 2^exposure before tonemapping.
    float exposure = 0.0f;
    Tonemapper tonemapper = Tonemapper::Aces;
    // After tonemapping (spec §C4 step 4), 0 off .. 1 strong. Vignette
    // darkens towards the corners of the whole image; sharpen is an
    // unsharp mask on the final (downsampled) pixels. Alpha is untouched.
    float vignette = 0.0f;
    float sharpen = 0.0f;

    // Clamped to what the GPU supports. 0 or 1 turns MSAA off.
    int msaaSamples = 4;

    bool operator==(const ViewSettings& o) const
    {
        return background == o.background && backgroundBlur == o.backgroundBlur &&
               backgroundColor == o.backgroundColor && gradientTop == o.gradientTop &&
               gradientBottom == o.gradientBottom &&
               environmentIntensity == o.environmentIntensity &&
               environmentLighting == o.environmentLighting && exposure == o.exposure &&
               tonemapper == o.tonemapper && vignette == o.vignette && sharpen == o.sharpen &&
               msaaSamples == o.msaaSamples;
    }
    bool operator!=(const ViewSettings& o) const { return !(*this == o); }

    bool hasEnvironmentBackground() const
    {
        return background == Background::Hdri || background == Background::Blurred;
    }
};
