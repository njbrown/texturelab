#pragma once

#include <QColor>
#include <QMetaType>
#include <QVector>
#include <algorithm>

class GradientPoint {
public:
    float position;
    QColor color;

    GradientPoint() : position(0.0f), color(Qt::black) {}
    GradientPoint(float position, const QColor& color)
        : position(position), color(color)
    {
    }
};

class Gradient {
public:
    QVector<GradientPoint> points;

    Gradient() {}
    Gradient(const QVector<GradientPoint>& points) : points(points) {}
    Gradient(const Gradient& other) : points(other.points) {}

    // Must match GRADIENT_MAX_POINTS in the node shaders
    // (texturelab/graphics/noderenderer.cpp): stops beyond it aren't rendered.
    static constexpr int MaxPoints = 32;

    // Returns false (and adds nothing) once the gradient is full.
    bool addPoint(GradientPoint point)
    {
        if (points.size() >= MaxPoints)
            return false;
        points.append(point);
        return true;
    }
    void sort();
    QColor sample(float position) const;

    // A gradient through evenly spaced colours (the first at 0, the last at
    // 1): as few stops as keep it within `tolerance` (0..255, per channel)
    // of every colour, and never more than `maxPoints`.
    static Gradient fromSamples(const QVector<QColor>& samples, int tolerance = 6,
                                int maxPoints = MaxPoints);

    // A gradient through colours read along a path, as closely as
    // `precision` (0..1) asks. At 0 it is two stops, the colour the path
    // starts in and the one it ends in; each step up allows another stop
    // and looks at the colours less blurred, until at 1 it follows them
    // pixel for pixel as far as MaxPoints stops can. Colours that need
    // fewer stops than are allowed get fewer.
    static Gradient traced(const QVector<QColor>& samples, qreal precision);
    // The most stops `traced` gives at a precision.
    static int tracedLimit(qreal precision);

    static Gradient defaultGradient();
};

Q_DECLARE_METATYPE(Gradient)
Q_DECLARE_METATYPE(GradientPoint)