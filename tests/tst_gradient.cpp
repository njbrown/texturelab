#include <QApplication>
#include <QImage>
#include <QLabel>
#include <QSettings>
#include <QSignalSpy>
#include <QSlider>
#include <QTemporaryDir>
#include <QtTest>

#include "gradient.h"
#include "gradientpicker.h"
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

    void precisionSetsHowManyStops();
    void aRampIsTwoStopsAtAnyPrecision();
    void lowPrecisionSeesPastNoise();
    void fullPrecisionFollowsEveryPixel();
    void precisionIsHeldToItsRange();

    void theSliderMakesThePickedGradientAgain();
    void theSliderLeavesAHandEditedGradientAlone();
    void theSliderLeavesAGradientThatWasNotPickedAlone();
    void theNextEditorOpensAtThePrecisionLastUsed();
    void precisionIsKeptInTheApplicationsSettings();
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

// A thousand colours of rust: slow drifts, bands, and jitter on every pixel.
static QVector<QColor> busy()
{
    QVector<QColor> samples;
    quint32 seed = 99;
    for (int i = 0; i < 1000; ++i) {
        seed = seed * 1664525u + 1013904223u;
        const int jitter = int((seed >> 16) % 31) - 15;
        const double drift = std::sin(i * 0.013) * 50 + std::sin(i * 0.11) * 25;
        const int band = (i / 90) % 2 ? 40 : 0;
        samples.append(QColor(qBound(0, int(150 + drift + band + jitter), 255),
                              qBound(0, int(90 + drift / 2 - band + jitter), 255),
                              qBound(0, int(50 + jitter), 255)));
    }
    return samples;
}

// Blue then yellow with a hard edge at 40%, jitter on every pixel.
static QVector<QColor> noisyFlag()
{
    QVector<QColor> samples;
    quint32 seed = 7;
    for (int i = 0; i < 500; ++i) {
        seed = seed * 1664525u + 1013904223u;
        const int jitter = int((seed >> 16) % 25) - 12;
        const QColor c = i < 200 ? QColor(30, 60, 200) : QColor(230, 200, 20);
        samples.append(QColor(qBound(0, c.red() + jitter, 255), qBound(0, c.green() + jitter, 255),
                              qBound(0, c.blue() - jitter, 255)));
    }
    return samples;
}

void TestGradient::precisionSetsHowManyStops()
{
    const QVector<QColor> samples = busy();
    // The least is the two ends; each step up allows more, to the limit.
    QCOMPARE(Gradient::traced(samples, 0.0).points.size(), 2);
    QCOMPARE(Gradient::tracedLimit(0.0), 2);
    QCOMPARE(Gradient::tracedLimit(1.0), int(Gradient::MaxPoints));
    int before = 2;
    for (int percent = 0; percent <= 100; percent += 10) {
        const Gradient g = Gradient::traced(samples, percent / 100.0);
        QVERIFY(g.points.size() <= Gradient::tracedLimit(percent / 100.0));
        QVERIFY2(g.points.size() >= before, qPrintable(QString::number(percent)));
        before = g.points.size();
    }
    QCOMPARE(Gradient::traced(samples, 1.0).points.size(), int(Gradient::MaxPoints));
    // Something this busy uses what it is allowed.
    QCOMPARE(Gradient::traced(samples, 0.2).points.size(), Gradient::tracedLimit(0.2));
}

void TestGradient::aRampIsTwoStopsAtAnyPrecision()
{
    QVector<QColor> samples;
    for (int i = 0; i < 256; ++i)
        samples.append(QColor(i, 255 - i, 40));
    for (int percent = 0; percent <= 100; percent += 5) {
        const Gradient g = Gradient::traced(samples, percent / 100.0);
        QCOMPARE(g.points.size(), 2);
        // The blur doesn't pull the ends towards the middle.
        QCOMPARE(g.points.first().color, QColor(0, 255, 40));
        QCOMPARE(g.points.last().color, QColor(255, 0, 40));
    }
}

void TestGradient::lowPrecisionSeesPastNoise()
{
    // Two colours and an edge are four stops, however much jitter is on
    // them: at the default precision the jitter takes none.
    const QVector<QColor> samples = noisyFlag();
    const Gradient g = Gradient::traced(samples, ScreenGradientPicker::DefaultPrecision);
    QVERIFY2(g.points.size() <= 5, qPrintable(QString::number(g.points.size())));
    const QColor left = g.sample(0.2f), right = g.sample(0.7f);
    QVERIFY(qAbs(left.red() - 30) <= 6 && qAbs(left.green() - 60) <= 6 &&
            qAbs(left.blue() - 200) <= 6);
    QVERIFY(qAbs(right.red() - 230) <= 6 && qAbs(right.green() - 200) <= 6 &&
            qAbs(right.blue() - 20) <= 6);
    // The edge is still where it was, and still an edge.
    QVERIFY(g.sample(0.36f).blue() > 150);
    QVERIFY(g.sample(0.44f).blue() < 70);
}

void TestGradient::fullPrecisionFollowsEveryPixel()
{
    // No blur at 1: the stops are colours that were under the path.
    const QVector<QColor> samples = noisyFlag();
    const Gradient g = Gradient::traced(samples, 1.0);
    QCOMPARE(g.points.size(), int(Gradient::MaxPoints));
    for (const auto& point : g.points) {
        const int at = int(std::lround(point.position * (samples.size() - 1)));
        QCOMPARE(point.color, samples[at]);
    }
    // A clean hard edge comes back exactly, with stops to spare.
    QVector<QColor> flag;
    for (int i = 0; i < 200; ++i)
        flag.append(i < 80 ? QColor(20, 30, 200) : QColor(240, 200, 10));
    const Gradient clean = Gradient::traced(flag, 1.0);
    QCOMPARE(clean.points.size(), 4);
    QCOMPARE(furthest(clean, flag), 0);
}

void TestGradient::precisionIsHeldToItsRange()
{
    const QVector<QColor> samples = busy();
    QCOMPARE(Gradient::traced(samples, -3.0).points.size(), 2);
    QCOMPARE(Gradient::traced(samples, 9.0).points.size(), int(Gradient::MaxPoints));
    QVERIFY(Gradient::traced({}, 0.5).points.isEmpty());
    QCOMPARE(Gradient::traced({QColor(9, 80, 200)}, 0.5).points.size(), 2);
    QCOMPARE(Gradient::traced({QColor(9, 80, 200), QColor(200, 80, 9)}, 0.0).points.size(), 2);
}

static bool sameStops(const Gradient& a, const Gradient& b)
{
    if (a.points.size() != b.points.size())
        return false;
    for (int i = 0; i < a.points.size(); ++i)
        if (a.points[i].position != b.points[i].position || a.points[i].color != b.points[i].color)
            return false;
    return true;
}

void TestGradient::theSliderMakesThePickedGradientAgain()
{
    GradientPickerDialog dialog;
    auto* slider = dialog.findChild<QSlider*>();
    QVERIFY(slider);
    QSignalSpy changed(&dialog, &GradientPickerDialog::onGradientChanged);

    dialog.setPrecision(0.5);
    dialog.showPicked(busy());
    QCOMPARE(changed.count(), 1);
    QVERIFY(sameStops(changed.last().at(0).value<Gradient>(), Gradient::traced(busy(), 0.5)));

    // Down: fewer stops, at once, with nothing picked again.
    slider->setValue(10);
    QCOMPARE(changed.count(), 2);
    const Gradient coarse = changed.last().at(0).value<Gradient>();
    QVERIFY(sameStops(coarse, Gradient::traced(busy(), 0.1)));
    QVERIFY(coarse.points.size() <= 5);
    // And back up: the detail is still there to be had.
    slider->setValue(100);
    QCOMPARE(changed.last().at(0).value<Gradient>().points.size(), int(Gradient::MaxPoints));

    // What it says beside the slider is what the gradient has.
    bool said = false;
    for (QLabel* label : dialog.findChildren<QLabel*>())
        said = said || label->text().contains(QStringLiteral("32 stops"));
    QVERIFY(said);
}

void TestGradient::theSliderLeavesAHandEditedGradientAlone()
{
    GradientPickerDialog dialog;
    auto* slider = dialog.findChild<QSlider*>();
    auto* stops = dialog.findChild<GradientSlider*>();
    QVERIFY(slider && stops);
    dialog.setPrecision(0.3);
    dialog.showPicked(busy());

    QSignalSpy changed(&dialog, &GradientPickerDialog::onGradientChanged);
    // A click on the bar adds a stop: the gradient is now the user's own.
    QTest::mouseClick(stops->viewport(), Qt::LeftButton, Qt::NoModifier,
                      stops->mapFromScene(QPointF(stops->sliderWidth * 0.37 + 10, 10)));
    QCOMPARE(changed.count(), 2); // the press, and the release that ends the drag
    const Gradient edited = stops->getGradient();
    QCOMPARE(edited.points.size(), Gradient::traced(busy(), 0.3).points.size() + 1);

    changed.clear();
    slider->setValue(90);
    QCOMPARE(changed.count(), 0);
    QVERIFY(sameStops(stops->getGradient(), edited));
}

void TestGradient::theSliderLeavesAGradientThatWasNotPickedAlone()
{
    GradientPickerDialog dialog;
    auto* slider = dialog.findChild<QSlider*>();
    auto* stops = dialog.findChild<GradientSlider*>();
    QVERIFY(slider && stops);
    QSignalSpy changed(&dialog, &GradientPickerDialog::onGradientChanged);

    // As opened on a node's gradient: the slider only sets up the next pick.
    slider->setValue(80);
    slider->setValue(5);
    QCOMPARE(changed.count(), 0);
    QCOMPARE(stops->getGradient().points.size(), 2);

    // A gradient given from outside after a pick is not a picked one either.
    dialog.showPicked(busy());
    Gradient given;
    given.addPoint(GradientPoint(0.0f, QColor(1, 2, 3)));
    given.addPoint(GradientPoint(0.5f, QColor(4, 5, 6)));
    given.addPoint(GradientPoint(1.0f, QColor(7, 8, 9)));
    dialog.setGradient(given);
    changed.clear();
    slider->setValue(60);
    QCOMPARE(changed.count(), 0);
    QVERIFY(sameStops(stops->getGradient(), given));
}

void TestGradient::theNextEditorOpensAtThePrecisionLastUsed()
{
    {
        GradientPickerDialog first;
        first.findChild<QSlider*>()->setValue(73);
    }
    GradientPickerDialog second;
    QCOMPARE(second.findChild<QSlider*>()->value(), 73);
    QCOMPARE(second.precision(), 0.73);
}

void TestGradient::precisionIsKeptInTheApplicationsSettings()
{
    // An application with a name has settings: in a folder of the test's.
    QTemporaryDir folder;
    QVERIFY(folder.isValid());
    const QSettings::Format format = QSettings::defaultFormat();
    QSettings::setDefaultFormat(QSettings::IniFormat);
    QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, folder.path());
    QCoreApplication::setOrganizationName(QStringLiteral("texturelab-test"));
    QCoreApplication::setApplicationName(QStringLiteral("tst_gradient"));

    QSettings().setValue(QStringLiteral("gradientPicker/precision"), 0.15);
    {
        GradientPickerDialog dialog;
        QCOMPARE(dialog.findChild<QSlider*>()->value(), 15);
        dialog.findChild<QSlider*>()->setValue(62);
    }
    QCOMPARE(QSettings().value(QStringLiteral("gradientPicker/precision")).toDouble(), 0.62);
    // Nonsense in the settings is passed over.
    QSettings().setValue(QStringLiteral("gradientPicker/precision"), 40.0);
    {
        GradientPickerDialog dialog;
        QCOMPARE(dialog.findChild<QSlider*>()->value(), 62);
    }

    QCoreApplication::setOrganizationName(QString());
    QCoreApplication::setApplicationName(QString());
    QSettings::setDefaultFormat(format);
}

QTEST_MAIN(TestGradient)
#include "tst_gradient.moc"
