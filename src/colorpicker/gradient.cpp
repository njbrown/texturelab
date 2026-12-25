#include "gradient.h"

#include <cmath>

void Gradient::sort()
{
    std::sort(points.begin(), points.end(),
              [](const GradientPoint& a, const GradientPoint& b) {
                  return a.position < b.position;
              });
}

QColor Gradient::sample(float position) const
{
    // Default color is black
    QColor color = Qt::black;

    if (points.size() == 0) {
        return color;
    }

    if (points.size() == 1) {
        return points[0].color;
    }

    // Find surrounding points
    int leftIdx = -1, rightIdx = -1;
    for (int i = 0; i < points.size(); ++i) {
        if (points[i].position <= position) {
            leftIdx = i;
        }
        if (points[i].position >= position && rightIdx == -1) {
            rightIdx = i;
            break;
        }
    }

    if (leftIdx >= 0 && rightIdx >= 0 && leftIdx != rightIdx) {
        // Interpolate between the two colors
        float t = (position - points[leftIdx].position) /
                  (points[rightIdx].position - points[leftIdx].position);
        QColor leftColor = points[leftIdx].color;
        QColor rightColor = points[rightIdx].color;

        color = QColor(
            leftColor.red() + t * (rightColor.red() - leftColor.red()),
            leftColor.green() + t * (rightColor.green() - leftColor.green()),
            leftColor.blue() + t * (rightColor.blue() - leftColor.blue()));
    }
    else if (leftIdx >= 0) {
        color = points[leftIdx].color;
    }
    else if (rightIdx >= 0) {
        color = points[rightIdx].color;
    }

    return color;
}

Gradient Gradient::fromSamples(const QVector<QColor>& samples, int tolerance, int maxPoints)
{
    Gradient gradient;
    const int n = samples.size();
    if (n == 0)
        return gradient;
    auto opaque = [&](int i) {
        const QColor& c = samples[i];
        return QColor(c.red(), c.green(), c.blue());
    };
    if (n == 1) {
        gradient.points = {GradientPoint(0.0f, opaque(0)), GradientPoint(1.0f, opaque(0))};
        return gradient;
    }
    maxPoints = qBound(2, maxPoints, int(MaxPoints));

    // Start from the two ends, then keep adding a stop on the colour the
    // stops so far are furthest from.
    QVector<int> stops = {0, n - 1};
    auto miss = [&](int i, int left, int right) {
        const float t = float(i - left) / float(right - left);
        const QColor a = samples[left], b = samples[right], c = samples[i];
        const float r = std::abs(c.red() - (a.red() + t * (b.red() - a.red())));
        const float g = std::abs(c.green() - (a.green() + t * (b.green() - a.green())));
        const float bl = std::abs(c.blue() - (a.blue() + t * (b.blue() - a.blue())));
        return std::max(r, std::max(g, bl));
    };
    while (stops.size() < maxPoints) {
        float worst = float(tolerance);
        int worstIndex = -1, after = 0;
        for (int s = 0; s + 1 < stops.size(); ++s) {
            for (int i = stops[s] + 1; i < stops[s + 1]; ++i) {
                const float m = miss(i, stops[s], stops[s + 1]);
                if (m > worst) {
                    worst = m;
                    worstIndex = i;
                    after = s;
                }
            }
        }
        if (worstIndex < 0)
            break;
        stops.insert(after + 1, worstIndex);
    }
    for (int i : stops)
        gradient.points.append(GradientPoint(float(i) / float(n - 1), opaque(i)));
    return gradient;
}

Gradient Gradient::defaultGradient()
{
    Gradient gradient;
    gradient.addPoint(GradientPoint(0.0, QColor(0, 0, 0, 255)));
    gradient.addPoint(GradientPoint(1.0, QColor(255, 255, 255, 255)));
    return gradient;
}