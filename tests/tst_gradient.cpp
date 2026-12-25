#include <QApplication>
#include <QImage>
#include <QtTest>

#include "gradient.h"
#include "screengradientpicker.h"

// Gradients made from colours sampled along a path: the stops chosen for a
// run of colours, and the colours read off the screen under a path.
class TestGradient : public QObject {
    Q_OBJECT

private slots:
    void aRampNeedsOnlyItsEnds();
    void aCornerGetsAStop();
    void aHardEdgeStaysHard();
    void noiseStopsAtTheLimit();
    void aSingleColourIsAFlatGradient();
    void stopsAreInOrderAndOpaque();

    void coloursFollowThePath();
    void aPathIsSampledEvenlyAlongItsLength();
    void aPathAcrossTwoScreensReadsBoth();
    void aHighDpiScreenIsReadInItsOwnPixels();
    void aClickIsNotAGradient();
    void aDragAcrossARampGivesTheRamp();
};

static int furthest(const Gradient& g, const QVector<QColor>& samples)
{
    int worst = 0;
    for (int i = 0; i < samples.size(); ++i) {
        const QColor c = g.sample(float(i) / float(samples.size() - 1));
        worst = qMax(worst, qAbs(c.red() - samples[i].red()));
        worst = qMax(worst, qAbs(c.green() - samples[i].green()));
        worst = qMax(worst, qAbs(c.blue() - samples[i].blue()));
    }
    return worst;
}

void TestGradient::aRampNeedsOnlyItsEnds()
{
    QVector<QColor> samples;
    for (int i = 0; i < 256; ++i)
        samples.append(QColor(i, 255 - i, 40));
    const Gradient g = Gradient::fromSamples(samples);
    QCOMPARE(g.points.size(), 2);
    QCOMPARE(g.points.first().color, QColor(0, 255, 40));
    QCOMPARE(g.points.last().color, QColor(255, 0, 40));
    QCOMPARE(g.points.first().position, 0.0f);
    QCOMPARE(g.points.last().position, 1.0f);
}

void TestGradient::aCornerGetsAStop()
{
    // Black to red to white: one stop in the middle, on the red.
    QVector<QColor> samples;
    for (int i = 0; i <= 100; ++i)
        samples.append(QColor(i * 255 / 100, 0, 0));
    for (int i = 1; i <= 100; ++i)
        samples.append(QColor(255, i * 255 / 100, i * 255 / 100));
    const Gradient g = Gradient::fromSamples(samples);
    QCOMPARE(g.points.size(), 3);
    QCOMPARE(g.points[1].color, QColor(255, 0, 0));
    QVERIFY(qAbs(g.points[1].position - 0.5f) < 0.01f);
    QVERIFY(furthest(g, samples) <= 6);
}

void TestGradient::aHardEdgeStaysHard()
{
    QVector<QColor> samples;
    for (int i = 0; i < 200; ++i)
        samples.append(i < 80 ? QColor(20, 30, 200) : QColor(240, 200, 10));
    const Gradient g = Gradient::fromSamples(samples);
    QCOMPARE(g.points.size(), 4);
    QVERIFY(furthest(g, samples) <= 6);
    // The two stops either side of the edge are one sample apart.
    QVERIFY(g.points[2].position - g.points[1].position < 1.5f / 199.0f);
}

void TestGradient::noiseStopsAtTheLimit()
{
    QVector<QColor> samples;
    quint32 seed = 12345;
    for (int i = 0; i < 1000; ++i) {
        seed = seed * 1664525u + 1013904223u;
        samples.append(QColor((seed >> 8) & 255, (seed >> 16) & 255, (seed >> 24) & 255));
    }
    QCOMPARE(Gradient::fromSamples(samples).points.size(), int(Gradient::MaxPoints));
    QCOMPARE(Gradient::fromSamples(samples, 6, 8).points.size(), 8);
    // Asking for more than the shaders take doesn't give more.
    QCOMPARE(Gradient::fromSamples(samples, 6, 500).points.size(), int(Gradient::MaxPoints));
}

void TestGradient::aSingleColourIsAFlatGradient()
{
    QVERIFY(Gradient::fromSamples({}).points.isEmpty());
    const Gradient one = Gradient::fromSamples({QColor(9, 80, 200)});
    QCOMPARE(one.points.size(), 2);
    QCOMPARE(one.sample(0.3f), QColor(9, 80, 200));
    const Gradient flat = Gradient::fromSamples(QVector<QColor>(50, QColor(9, 80, 200)));
    QCOMPARE(flat.points.size(), 2);
}

void TestGradient::stopsAreInOrderAndOpaque()
{
    QVector<QColor> samples;
    for (int i = 0; i < 300; ++i)
        samples.append(QColor::fromHsv(i % 360, 255, 255, 40)); // see-through on purpose
    const Gradient g = Gradient::fromSamples(samples);
    QVERIFY(g.points.size() > 2);
    for (int i = 0; i < g.points.size(); ++i) {
        QCOMPARE(g.points[i].color.alpha(), 255);
        if (i)
            QVERIFY(g.points[i].position > g.points[i - 1].position);
    }
}

// A screen at `at`, `scale` image pixels to the logical pixel, each pixel
// coloured (x, y, tag).
static ScreenShot screenAt(const QRect& at, int tag, int scale = 1)
{
    QImage image(at.width() * scale, at.height() * scale, QImage::Format_RGB32);
    for (int y = 0; y < image.height(); ++y)
        for (int x = 0; x < image.width(); ++x)
            image.setPixelColor(x, y, QColor(x % 256, y % 256, tag));
    return {at, image};
}

void TestGradient::coloursFollowThePath()
{
    const QVector<ScreenShot> screens = {screenAt(QRect(0, 0, 200, 100), 7)};
    // Along a row, then down a column.
    const QVector<QColor> row =
        ScreenGradientPicker::colorsAlong(screens, {QPointF(10.5, 20.5), QPointF(60.5, 20.5)});
    QCOMPARE(row.size(), 51);
    QCOMPARE(row.first(), QColor(10, 20, 7));
    QCOMPARE(row[25], QColor(35, 20, 7));
    QCOMPARE(row.last(), QColor(60, 20, 7));

    const QVector<QColor> bent = ScreenGradientPicker::colorsAlong(
        screens, {QPointF(10.5, 20.5), QPointF(60.5, 20.5), QPointF(60.5, 70.5)});
    QCOMPARE(bent.size(), 101);
    QCOMPARE(bent[50], QColor(60, 20, 7));
    QCOMPARE(bent[75], QColor(60, 45, 7));
    QCOMPARE(bent.last(), QColor(60, 70, 7));
}

void TestGradient::aPathIsSampledEvenlyAlongItsLength()
{
    // However the mouse reported it: many points close together, then one
    // far away. The colours are still spaced by distance.
    const QVector<ScreenShot> screens = {screenAt(QRect(0, 0, 200, 100), 0)};
    QVector<QPointF> path;
    for (int i = 0; i <= 40; ++i)
        path.append(QPointF(0.5 + i * 0.25, 5.5)); // 10 pixels in 40 steps
    path.append(QPointF(100.5, 5.5));               // 90 more in one
    const QVector<QColor> colors = ScreenGradientPicker::colorsAlong(screens, path);
    QCOMPARE(colors.size(), 101);
    for (int i = 0; i < colors.size(); ++i)
        QCOMPARE(colors[i].red(), i);

    // A long path is thinned to the number asked for, ends kept.
    const QVector<QColor> few = ScreenGradientPicker::colorsAlong(screens, path, 11);
    QCOMPARE(few.size(), 11);
    QCOMPARE(few.first().red(), 0);
    QCOMPARE(few[5].red(), 50);
    QCOMPARE(few.last().red(), 100);
}

void TestGradient::aPathAcrossTwoScreensReadsBoth()
{
    const QVector<ScreenShot> screens = {screenAt(QRect(0, 0, 100, 100), 1),
                                         screenAt(QRect(100, 0, 100, 100), 2)};
    const QVector<QColor> colors =
        ScreenGradientPicker::colorsAlong(screens, {QPointF(90.5, 50.5), QPointF(110.5, 50.5)});
    QCOMPARE(colors.size(), 21);
    QCOMPARE(colors.first(), QColor(90, 50, 1));
    QCOMPARE(colors[9], QColor(99, 50, 1));
    QCOMPARE(colors[10], QColor(0, 50, 2));
    QCOMPARE(colors.last(), QColor(10, 50, 2));

    // Off every screen: the nearest pixel that is on one.
    const QVector<QColor> off =
        ScreenGradientPicker::colorsAlong(screens, {QPointF(250.5, -30.5), QPointF(250.5, -30.5)});
    QCOMPARE(off.size(), 1);
    QCOMPARE(off.first(), QColor(99, 0, 2));
}

void TestGradient::aHighDpiScreenIsReadInItsOwnPixels()
{
    const QVector<ScreenShot> screens = {screenAt(QRect(0, 0, 100, 100), 3, 2)};
    const QVector<QColor> colors =
        ScreenGradientPicker::colorsAlong(screens, {QPointF(10.25, 5.25), QPointF(20.25, 5.25)});
    QCOMPARE(colors.first(), QColor(20, 10, 3));
    QCOMPARE(colors.last(), QColor(40, 10, 3));
}

void TestGradient::aClickIsNotAGradient()
{
    const QVector<ScreenShot> screens = {screenAt(QRect(0, 0, 200, 100), 0)};
    QVERIFY(ScreenGradientPicker::gradientAlong(screens, {}).points.isEmpty());
    QVERIFY(ScreenGradientPicker::gradientAlong(screens, {QPointF(5, 5)}).points.isEmpty());
    QVERIFY(ScreenGradientPicker::gradientAlong(screens, {QPointF(5, 5), QPointF(6, 6)})
                .points.isEmpty());
}

void TestGradient::aDragAcrossARampGivesTheRamp()
{
    // Red rises with x: a drag from x = 20 to x = 180 is a two-stop ramp.
    const QVector<ScreenShot> screens = {screenAt(QRect(0, 0, 200, 100), 9)};
    const Gradient g =
        ScreenGradientPicker::gradientAlong(screens, {QPointF(20.5, 40.5), QPointF(180.5, 40.5)});
    QCOMPARE(g.points.size(), 2);
    QCOMPARE(g.points.first().color, QColor(20, 40, 9));
    QCOMPARE(g.points.last().color, QColor(180, 40, 9));
    // Dragged the other way, it is the other way round.
    const Gradient back =
        ScreenGradientPicker::gradientAlong(screens, {QPointF(180.5, 40.5), QPointF(20.5, 40.5)});
    QCOMPARE(back.points.first().color, QColor(180, 40, 9));
}

QTEST_MAIN(TestGradient)
#include "tst_gradient.moc"
