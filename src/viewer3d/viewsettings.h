#pragma once

#include <QColor>
#include <QString>
#include <QVector3D>

// A punctual light, as the PBR shader takes it (KHR_lights_punctual).
struct ViewLight {
    enum class Type { Directional = 0, Point = 1 };
    Type type = Type::Directional;
    QVector3D direction = {0, -1, 0}; // directional: the way it travels
    QVector3D position;               // point
    QVector3D color = {1, 1, 1};      // linear
    float intensity = 1.0f;
    float range = 0.0f; // point: 0 is unlimited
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

    // Clamped to what the GPU supports. 0 or 1 turns MSAA off.
    int msaaSamples = 4;

    bool operator==(const ViewSettings& o) const
    {
        return background == o.background && backgroundBlur == o.backgroundBlur &&
               backgroundColor == o.backgroundColor && gradientTop == o.gradientTop &&
               gradientBottom == o.gradientBottom &&
               environmentIntensity == o.environmentIntensity &&
               environmentLighting == o.environmentLighting && exposure == o.exposure &&
               tonemapper == o.tonemapper && msaaSamples == o.msaaSamples;
    }
    bool operator!=(const ViewSettings& o) const { return !(*this == o); }

    bool hasEnvironmentBackground() const
    {
        return background == Background::Hdri || background == Background::Blurred;
    }
};
