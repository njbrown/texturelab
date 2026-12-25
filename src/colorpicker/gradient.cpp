#include "gradient.h"

#include <cmath>

namespace {

int channelOf(const QColor& c, int channel)
{
    return channel == 0 ? c.red() : channel == 1 ? c.green() : c.blue();
}

// How much the colours jitter from one to the next (a standard deviation,
// 0..255): the middle size of their second differences, which edges and
// slow changes leave alone.
double jitter(const QVector<QColor>& colors)
{
    const int n = colors.size();
    if (n < 5)
        return 0.0;
    double worst = 0.0;
    QVector<double> bends(n - 2);
    for (int channel = 0; channel < 3; ++channel) {
        for (int i = 1; i + 1 < n; ++i)
            bends[i - 1] = std::abs(channelOf(colors[i - 1], channel) -
                                    2 * channelOf(colors[i], channel) +
                                    channelOf(colors[i + 1], channel));
        const auto middle = bends.begin() + bends.size() / 2;
        std::nth_element(bends.begin(), middle, bends.end());
        worst = std::max(worst, *middle / 0.6745 / std::sqrt(6.0));
    }
    return worst;
}

// Each colour averaged with its neighbours `radius` either side. Where the
// path's end cuts the neighbourhood short, the average would sit half way
// into what is left of it, and a ramp would lose its end colours: there the
// colour is read off a straight line through the neighbourhood instead. The
// line is trusted as far as its slope stands clear of `noise` (the colours'
// jitter): on a flat, noisy stretch it would only swing with the noise.
QVector<QColor> blurred(const QVector<QColor>& colors, int radius, double noise)
{
    const int n = colors.size();
    if (radius <= 0 || n < 3)
        return colors;
    // Running sums of the colours, and of each colour times its place.
    QVector<double> sum(3 * (n + 1), 0.0), moment(3 * (n + 1), 0.0);
    for (int i = 0; i < n; ++i) {
        for (int channel = 0; channel < 3; ++channel) {
            const double v = channelOf(colors[i], channel);
            sum[3 * (i + 1) + channel] = sum[3 * i + channel] + v;
            moment[3 * (i + 1) + channel] = moment[3 * i + channel] + v * i;
        }
    }
    auto squares = [](double m) { return m * (m + 1) * (2 * m + 1) / 6.0; };
    QVector<QColor> out(n);
    for (int i = 0; i < n; ++i) {
        const int lo = qMax(0, i - radius), hi = qMin(n - 1, i + radius);
        const double count = hi - lo + 1;
        // Sums of (j - i) and of (j - i) squared over the neighbourhood.
        const double s1 = (lo + hi) * count / 2.0 - i * count;
        const double s2 = squares(hi - i) + squares(i - lo);
        const double spread = count * s2 - s1 * s1;
        int rgb[3];
        for (int channel = 0; channel < 3; ++channel) {
            const double t0 = sum[3 * (hi + 1) + channel] - sum[3 * lo + channel];
            const double t1 =
                moment[3 * (hi + 1) + channel] - moment[3 * lo + channel] - i * t0;
            double v = t0 / count;
            if (s1 != 0.0 && spread > 0.0) {
                const double slope = (count * t1 - s1 * t0) / spread;
                const double doubt = 4.0 * noise * noise * count / spread;
                if (slope != 0.0)
                    v -= slope * (s1 / count) * (slope * slope / (slope * slope + doubt));
            }
            rgb[channel] = qBound(0, int(std::lround(v)), 255);
        }
        out[i] = QColor(rgb[0], rgb[1], rgb[2]);
    }
    return out;
}

} // namespace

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
    auto insert = [&]() {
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
    };
    // A stop that later ones have made needless (the first guess at a
    // corner, once the corner itself has a stop) is taken out again.
    auto prune = [&]() {
        bool pruned = false;
        for (int s = 1; s + 1 < stops.size();) {
            bool needed = false;
            for (int i = stops[s - 1] + 1; i < stops[s + 1] && !needed; ++i)
                needed = miss(i, stops[s - 1], stops[s + 1]) > float(tolerance);
            if (needed) {
                ++s;
            }
            else {
                stops.remove(s);
                pruned = true;
            }
        }
        return pruned;
    };
    // Taking stops out can make room, at the limit, for ones that are
    // needed: a few rounds settle it.
    for (int round = 0; round < 4; ++round) {
        insert();
        if (!prune())
            break;
    }
    for (int i : stops)
        gradient.points.append(GradientPoint(float(i) / float(n - 1), opaque(i)));
    return gradient;
}

int Gradient::tracedLimit(qreal precision)
{
    return 2 + int(std::lround(qBound(0.0, double(precision), 1.0) * (MaxPoints - 2)));
}

Gradient Gradient::traced(const QVector<QColor>& samples, qreal precision)
{
    const double p = qBound(0.0, double(precision), 1.0);
    const int limit = tracedLimit(p);
    // Less precise is a wider blur, about a quarter of the stretch each stop
    // would have if they were shared out evenly, and none at all at 1.
    const int radius = int(std::lround(samples.size() * 0.25 / (limit - 1) * (1.0 - p)));
    // A stop wherever the blurred colours stray this far from the gradient:
    // further when less precise, and far enough that what jitter the blur
    // has left doesn't take stops of its own (until, towards 1, the jitter
    // is what is asked for).
    const double noise = jitter(samples);
    const double left = noise / std::sqrt(2.0 * radius + 1.0);
    const int tolerance = int(
        std::lround(3.0 + 5.0 * (1.0 - p) + 6.0 * left * std::min(1.0, 2.0 * (1.0 - p))));
    return fromSamples(blurred(samples, radius, noise), tolerance, limit);
}

Gradient Gradient::defaultGradient()
{
    Gradient gradient;
    gradient.addPoint(GradientPoint(0.0, QColor(0, 0, 0, 255)));
    gradient.addPoint(GradientPoint(1.0, QColor(255, 255, 255, 255)));
    return gradient;
}