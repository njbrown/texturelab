// The 3D view's offscreen pipeline (spec §C4/§C5.4): captures are
// deterministic, backgrounds composite as picked, and alpha is right on a
// transparent background.
#include <glformat.h>
#include <QApplication>
#include <QDir>
#include <QElapsedTimer>
#include <QSet>
#include <QOpenGLTexture>
#include <QSurfaceFormat>
#include <QtTest>

#include "viewer3d.h"
#include "iblsampler.h"

class TestViewer3D : public QObject {
    Q_OBJECT

    Viewer3D* viewer = nullptr;
    const QSize size{96, 72};

    QImage render(const ViewSettings& settings, int supersampling = 1, bool opaque = false)
    {
        viewer->setViewSettings(settings);
        return viewer->renderImage(size, supersampling, opaque);
    }

    // A key light from the upper left, casting a shadow.
    static ViewLight sun(float softness = 1.5f)
    {
        ViewLight light;
        light.type = ViewLight::Type::Directional;
        light.direction = QVector3D(0.5f, -1.0f, 0.35f).normalized();
        light.intensity = 3.0f;
        light.shadow.enabled = true;
        light.shadow.resolution = 1024;
        light.shadow.softness = softness;
        return light;
    }

    static ViewFloor floorUnder(float height)
    {
        ViewFloor floor;
        floor.enabled = true;
        floor.height = height;
        floor.size = 12.0f;
        return floor;
    }

    // Puts the scene back as the other tests expect it.
    void resetScene()
    {
        viewer->setLights({});
        viewer->setFloor(ViewFloor());
        viewer->setModel("sphere");
        viewer->clearHeightTexture();
        viewer->setCamera(Viewer3D::Camera());
    }

    // Compares a capture with tests/fixtures/shadows/<name>.png, allowing
    // for GPUs filtering a little differently (spec §C5.4: "shadow fixtures
    // match reference images"). TEXTURELAB_UPDATE_FIXTURES=1 rewrites them.
    void compareWithReference(const QImage& image, const QString& name)
    {
        const QString dir = QStringLiteral(TEXTURELAB_FIXTURES_DIR "/shadows");
        const QString path = dir + "/" + name + ".png";
        if (qEnvironmentVariableIntValue("TEXTURELAB_UPDATE_FIXTURES")) {
            QDir().mkpath(dir);
            QVERIFY(image.save(path));
            return;
        }
        const QImage reference = QImage(path).convertToFormat(QImage::Format_RGBA8888);
        QVERIFY2(!reference.isNull(), qPrintable("missing reference " + path));
        QCOMPARE(image.size(), reference.size());

        int off = 0;
        double total = 0;
        for (int y = 0; y < image.height(); ++y)
            for (int x = 0; x < image.width(); ++x) {
                const QColor a = image.pixelColor(x, y);
                const QColor b = reference.pixelColor(x, y);
                const int d = qMax(qMax(qAbs(a.red() - b.red()), qAbs(a.green() - b.green())),
                                   qMax(qAbs(a.blue() - b.blue()), qAbs(a.alpha() - b.alpha())));
                total += d;
                off += d > 24;
            }
        const int pixels = image.width() * image.height();
        const double mean = total / pixels;
        if (off > pixels / 50 || mean > 3.0) {
            image.save(QDir::temp().filePath(name + ".actual.png"));
            QFAIL(qPrintable(QString("%1 differs from its reference: %2 pixels off, mean %3 "
                                     "(saved %4)")
                                 .arg(name)
                                 .arg(off)
                                 .arg(mean)
                                 .arg(QDir::temp().filePath(name + ".actual.png"))));
        }
    }

private slots:
    void initTestCase()
    {
        viewer = new Viewer3D();
        // The app's HDRIs live in its own resources; the library has one.
        viewer->setDefaultEnvironment(":assets/panorama.hdr");
        viewer->resize(320, 240);
        viewer->show();
        QVERIFY(QTest::qWaitForWindowExposed(viewer));
        QTRY_VERIFY(viewer->isValid());
        // First paint builds the renderer and the environment.
        viewer->grabFramebuffer();
    }

    void cleanupTestCase() { delete viewer; }

    void captureIsDeterministic()
    {
        ViewSettings s;
        s.background = ViewSettings::Background::Blurred;
        const QImage a = render(s, 2);
        const QImage b = render(s, 2);
        QVERIFY(!a.isNull());
        QCOMPARE(a.size(), size);
        QCOMPARE(a.format(), QImage::Format_RGBA8888);
        QCOMPARE(a, b);
    }

    void transparentBackgroundHasAlpha()
    {
        ViewSettings s;
        s.background = ViewSettings::Background::Transparent;
        const QImage image = render(s, 2);
        QCOMPARE(image.pixelColor(0, 0).alpha(), 0);
        QCOMPARE(image.pixelColor(size.width() - 1, size.height() - 1).alpha(), 0);
        const QColor centre = image.pixelColor(size.width() / 2, size.height() / 2);
        QCOMPARE(centre.alpha(), 255);
        QVERIFY(centre.red() > 20); // lit, not black

        // Antialiased: the silhouette has partly covered pixels.
        int partial = 0;
        for (int y = 0; y < image.height(); ++y)
            for (int x = 0; x < image.width(); ++x) {
                const int a = image.pixelColor(x, y).alpha();
                partial += a > 0 && a < 255;
            }
        QVERIFY(partial > 0);
    }

    void opaqueCaptureFillsTheBackground()
    {
        ViewSettings s;
        s.background = ViewSettings::Background::Transparent;
        s.backgroundColor = QColor(10, 200, 30);
        const QImage image = render(s, 1, true);
        QCOMPARE(image.pixelColor(0, 0), QColor(10, 200, 30));
    }

    void flatColourIsExact()
    {
        // Composited after tonemapping: what you pick is what you get.
        ViewSettings s;
        s.background = ViewSettings::Background::Color;
        s.backgroundColor = QColor(200, 10, 30);
        s.exposure = 2.0f;
        const QImage image = render(s);
        QCOMPARE(image.pixelColor(0, 0), QColor(200, 10, 30));
    }

    void gradientRunsTopToBottom()
    {
        ViewSettings s;
        s.background = ViewSettings::Background::Gradient;
        s.gradientTop = QColor(250, 250, 250);
        s.gradientBottom = QColor(0, 0, 0);
        const QImage image = render(s);
        QVERIFY(image.pixelColor(0, 0).red() > 240);
        QVERIFY(image.pixelColor(0, size.height() - 1).red() < 10);
    }

    void exposureBrightens()
    {
        ViewSettings s;
        s.background = ViewSettings::Background::Hdri;
        const QImage normal = render(s);
        s.exposure = 1.0f;
        const QImage brighter = render(s);
        const QPoint p(size.width() / 2, size.height() / 2);
        QVERIFY(brighter.pixelColor(p).lightness() > normal.pixelColor(p).lightness());
    }

    // Shadows (spec §C4) and the shadow catcher (§C3).

    void catcherShowsTheShadowAsAlpha()
    {
        // The same view with and without the shadow: on a transparent
        // background, what the shadow adds is black, with alpha.
        auto capture = [&](bool shadow) {
            ViewLight light = sun();
            light.shadow.enabled = shadow;
            viewer->setLights({light});
            viewer->setFloor(floorUnder(-2.0f));
            viewer->setCamera({0, 25, 9, {0, -0.5f, 0}, 45});
            ViewSettings s;
            s.background = ViewSettings::Background::Transparent;
            // No ambient light to fill the shadow: the umbra is opaque.
            s.environmentLighting = false;
            return render(s, 2);
        };
        const QImage lit = capture(false);
        const QImage shadowed = capture(true);
        resetScene();

        int shadowPixels = 0;
        int darkest = 0;
        for (int y = 0; y < size.height(); ++y)
            for (int x = 0; x < size.width(); ++x) {
                if (lit.pixelColor(x, y).alpha() != 0)
                    continue; // the sphere
                const QColor c = shadowed.pixelColor(x, y);
                if (c.alpha() == 0)
                    continue;
                ++shadowPixels;
                darkest = qMax(darkest, c.alpha());
                QVERIFY2(c.red() < 8 && c.green() < 8 && c.blue() < 8,
                         qPrintable(c.name(QColor::HexArgb)));
            }
        QVERIFY2(shadowPixels > 100, qPrintable(QString::number(shadowPixels)));
        QVERIFY2(darkest > 240, qPrintable(QString::number(darkest)));
        // Away from the sphere the floor is invisible.
        QCOMPARE(shadowed.pixelColor(size.width() - 1, 0).alpha(), 0);
        QCOMPARE(shadowed.pixelColor(size.width() - 1, size.height() - 1).alpha(), 0);
        // Without a shadow the floor shows nothing at all.
        QCOMPARE(lit.pixelColor(2, size.height() - 3).alpha(), 0);
    }

    void shadowMapsAreCached()
    {
        viewer->setLights({sun()});
        viewer->setFloor(floorUnder(-2.0f));
        ViewSettings s;
        render(s);
        const int before = viewer->shadowRenderCount();
        // The camera doesn't change shadows.
        viewer->setCamera({40, 10, 8, {}, 45});
        render(s);
        render(s);
        QCOMPARE(viewer->shadowRenderCount(), before);
        // The lights do.
        viewer->setLights({sun(3.0f)});
        render(s);
        QCOMPARE(viewer->shadowRenderCount(), before + 1);
        // So does a new height map, even with the same texture id.
        viewer->setHeightScale(0.2f);
        render(s);
        QCOMPARE(viewer->shadowRenderCount(), before + 1); // no height map yet
        viewer->setModel("cube");
        render(s);
        QCOMPARE(viewer->shadowRenderCount(), before + 2);
        resetScene();
        viewer->setHeightScale(0.1f);
    }

    void pickingFindsTheMeshAndTheFloor()
    {
        viewer->setFloor(floorUnder(-2.0f));
        viewer->setCamera({0, 20, 9, {0, -0.5f, 0}, 45});
        viewer->grabFramebuffer(); // the view's matrices, as shown
        const QPoint centre(viewer->width() / 2, viewer->height() / 2);
        const auto onMesh = viewer->pickAt(centre);
        QCOMPARE(onMesh.object, 1);
        QVERIFY2(qAbs(onMesh.position.length() - 2.0f) < 0.05f, "on the sphere's surface");
        QVERIFY(QVector3D::dotProduct(onMesh.normal, onMesh.position.normalized()) > 0.95f);

        const auto onFloor = viewer->pickAt(QPoint(viewer->width() / 2, viewer->height() - 4));
        QCOMPARE(onFloor.object, 2);
        QVERIFY(qAbs(onFloor.position.y() + 2.0f) < 1e-3f);
        QVERIFY(onFloor.normal.y() > 0.99f);

        QCOMPARE(viewer->pickAt(QPoint(2, 2)).object, 0); // the sky
        viewer->setModelVisible(false);
        QVERIFY(viewer->pickAt(centre).object != 1); // hidden things aren't picked
        viewer->setModelVisible(true);
        resetScene();
    }

    void lightHelpersArePickedNotCaptured()
    {
        ViewLight point;
        point.type = ViewLight::Type::Point;
        point.position = QVector3D(0, 0, -3); // between the camera and the sphere
        point.intensity = 0.0f;               // its helper, not its light
        viewer->setCamera(Viewer3D::Camera());
        ViewSettings s;
        s.background = ViewSettings::Background::Color;
        viewer->setViewSettings(s);
        const QImage without = viewer->renderImage(size);
        viewer->setLights({point});
        viewer->setSelectedLight(0);
        viewer->grabFramebuffer();
        const QPoint centre(viewer->width() / 2, viewer->height() / 2);
        QCOMPARE(viewer->lightAt(centre), 0);
        QCOMPARE(viewer->lightAt(QPoint(5, 5)), -1);
        // Captures leave helpers and the gizmo out.
        QCOMPARE(viewer->renderImage(size), without);
        viewer->setSelectedLight(-1);
        resetScene();
    }

    void shadowFixtureSphere()
    {
        viewer->setLights({sun()});
        viewer->setFloor(floorUnder(-2.0f));
        viewer->setCamera({20, 20, 10, {0, -0.5f, 0}, 45});
        ViewSettings s;
        s.background = ViewSettings::Background::Gradient;
        s.gradientTop = QColor(200, 200, 205);
        s.gradientBottom = QColor(150, 150, 155);
        s.environmentIntensity = 0.5f;
        viewer->setViewSettings(s);
        const QImage image = viewer->renderImage(QSize(160, 120), 2);
        resetScene();
        compareWithReference(image, "directional-sphere");
    }

    void shadowFixtureSpotCube()
    {
        ViewLight spot;
        spot.type = ViewLight::Type::Spot;
        spot.position = QVector3D(-3.0f, 5.0f, -2.0f);
        spot.direction = (QVector3D(0, -1, 0) - spot.position).normalized();
        spot.intensity = 60.0f;
        spot.innerAngle = 18.0f;
        spot.outerAngle = 30.0f;
        spot.shadow.enabled = true;
        spot.shadow.resolution = 1024;
        viewer->setModel("cube");
        viewer->setLights({spot});
        viewer->setFloor(floorUnder(-1.0f));
        viewer->setCamera({-30, 25, 9, {0, -0.5f, 0}, 45});
        ViewSettings s;
        s.background = ViewSettings::Background::Transparent;
        s.environmentIntensity = 0.3f;
        viewer->setViewSettings(s);
        const QImage image = viewer->renderImage(QSize(160, 120), 2);
        resetScene();
        compareWithReference(image, "spot-cube");
    }

    // Vignette and sharpen (spec §C4 step 4).

    void vignetteDarkensTheCornersOnly()
    {
        ViewSettings s;
        s.background = ViewSettings::Background::Color;
        s.backgroundColor = QColor(200, 200, 200);
        const QImage plain = render(s, 1);
        s.vignette = 1.0f;
        const QImage vignetted = render(s, 1);
        const QPoint centre(size.width() / 2, size.height() / 2 - 60); // background above the sphere
        QCOMPARE(vignetted.pixelColor(centre), plain.pixelColor(centre));
        QVERIFY2(vignetted.pixelColor(1, 1).red() < plain.pixelColor(1, 1).red() - 60,
                 qPrintable(vignetted.pixelColor(1, 1).name()));

        // Tiles join without a seam: the vignette is of the whole image.
        viewer->setMaxRenderTile(64);
        const QImage tiled = viewer->renderImage(size, 2);
        viewer->setMaxRenderTile(0);
        const QImage whole = viewer->renderImage(size, 2);
        int off = 0;
        for (int y = 0; y < size.height(); ++y)
            for (int x = 0; x < size.width(); ++x)
                off += qAbs(tiled.pixelColor(x, y).red() - whole.pixelColor(x, y).red()) > 2;
        QVERIFY2(off < size.width() * size.height() / 200, qPrintable(QString::number(off)));

        // Alpha is untouched.
        s.background = ViewSettings::Background::Transparent;
        const QImage clear = render(s, 1);
        viewer->setViewSettings(ViewSettings());
        QCOMPARE(clear.pixelColor(1, 1).alpha(), 0);
    }

    void sharpenRaisesEdgeContrast()
    {
        ViewSettings s;
        s.background = ViewSettings::Background::Transparent;
        const QImage soft = render(s, 2);
        s.sharpen = 1.0f;
        const QImage sharp = render(s, 2);
        // Contrast across neighbours goes up; alpha stays as it was.
        auto contrast = [&](const QImage& image) {
            double sum = 0;
            for (int y = 0; y < size.height(); ++y)
                for (int x = 1; x < size.width(); ++x)
                    sum += qAbs(image.pixelColor(x, y).red() - image.pixelColor(x - 1, y).red());
            return sum;
        };
        QVERIFY2(contrast(sharp) > contrast(soft) * 1.1,
                 qPrintable(QString("%1 vs %2").arg(contrast(sharp)).arg(contrast(soft))));
        for (int y = 0; y < size.height(); y += 7)
            for (int x = 0; x < size.width(); x += 7)
                QCOMPARE(sharp.pixelColor(x, y).alpha(), soft.pixelColor(x, y).alpha());
        // Supersampled or not, it works on the final pixels: tiling doesn't
        // change it.
        viewer->setMaxRenderTile(64);
        const QImage tiled = viewer->renderImage(size, 2);
        viewer->setMaxRenderTile(0);
        int off = 0;
        for (int y = 0; y < size.height(); ++y)
            for (int x = 0; x < size.width(); ++x)
                off += qAbs(tiled.pixelColor(x, y).red() - sharp.pixelColor(x, y).red()) > 2;
        QVERIFY2(off < size.width() * size.height() / 200, qPrintable(QString::number(off)));
        viewer->setViewSettings(ViewSettings());
    }

    // A point light above and to the left: its own cube map (spec §C4, C-4).
    static ViewLight bulb(bool shadow = true)
    {
        ViewLight light;
        light.type = ViewLight::Type::Point;
        light.position = QVector3D(-2.0f, 3.0f, 1.0f);
        light.intensity = 40.0f;
        light.shadow.enabled = shadow;
        light.shadow.resolution = 1024;
        return light;
    }

    // Where the image is brightest on the sphere: the mean of its top pixels.
    static QPointF brightSpot(const QImage& image)
    {
        QList<QPair<int, QPoint>> pixels;
        for (int y = 0; y < image.height(); ++y)
            for (int x = 0; x < image.width(); ++x) {
                const QColor c = image.pixelColor(x, y);
                pixels.append({c.red() * 2 + c.green() * 7 + c.blue(), QPoint(x, y)});
            }
        std::sort(pixels.begin(), pixels.end(),
                  [](const auto& a, const auto& b) { return a.first > b.first; });
        QPointF sum;
        const int n = 20;
        for (int i = 0; i < n; ++i)
            sum += pixels[i].second;
        return sum / n;
    }

    // Outdoor Daylight's sun (spec §C7): a directional light from the HDRI's
    // brightest spot lights the sphere where the HDRI itself does, however the
    // environment is turned.
    void sunFollowsTheBrightestSpotOfTheHdri()
    {
        QFile file(":assets/panorama.hdr");
        QVERIFY(file.open(QFile::ReadOnly));
        const QVector3D spot = brightestPanoramaDirection(file.readAll());
        QVERIFY(!spot.isNull());
        QVERIFY2(spot.y() > 0.0f, "the sun is in the sky");

        for (float rotation : {0.0f, 60.0f, 120.0f, 180.0f, 240.0f, 300.0f}) {
            const QVector3D toSun = rotatePanoramaDirection(spot, rotation);
            viewer->loadEnvironment(":assets/panorama.hdr", rotation);
            viewer->setCamera({0, 10, 7, {}, 45});
            ViewSettings s;
            s.background = ViewSettings::Background::Color;
            s.backgroundColor = Qt::black;
            const QPointF fromEnv = brightSpot(render(s, 2));

            ViewLight sunLight;
            sunLight.direction = -toSun;
            sunLight.intensity = 3.0f;
            viewer->setLights({sunLight});
            s.environmentLighting = false;
            const QPointF fromLight = brightSpot(render(s, 2));
            viewer->setLights({});
            const QPointF d = fromEnv - fromLight;
            QVERIFY2(std::hypot(d.x(), d.y()) < size.width() * 0.08,
                     qPrintable(QString("rotation %1: env %2,%3 light %4,%5")
                                    .arg(rotation)
                                    .arg(fromEnv.x())
                                    .arg(fromEnv.y())
                                    .arg(fromLight.x())
                                    .arg(fromLight.y())));
        }
        viewer->loadEnvironment(":assets/panorama.hdr", 0.0f);
        resetScene();
    }

    void pointLightCastsAShadow()
    {
        auto capture = [&](bool shadow) {
            viewer->setLights({bulb(shadow)});
            viewer->setFloor(floorUnder(-1.5f));
            viewer->setCamera({0, 60, 10, {0, -0.5f, 0}, 45});
            ViewSettings s;
            s.background = ViewSettings::Background::Transparent;
            s.environmentLighting = false;
            return render(s, 2);
        };
        const QImage lit = capture(false);
        const QImage shadowed = capture(true);
        resetScene();

        // The floor shows the shadow, on the side away from the light (the
        // camera looks back along z: the light's -x is on screen right).
        int left = 0, right = 0;
        double sphereDiff = 0;
        int spherePixels = 0;
        for (int y = 0; y < size.height(); ++y)
            for (int x = 0; x < size.width(); ++x) {
                const QColor a = lit.pixelColor(x, y);
                const QColor b = shadowed.pixelColor(x, y);
                if (a.alpha() == 0) {
                    if (b.alpha() > 128)
                        (x < size.width() / 2 ? left : right)++;
                    continue;
                }
                // The sphere: where it faces the light it's as lit as
                // without shadows (no acne).
                if (a.red() > 60) {
                    sphereDiff += qAbs(a.red() - b.red());
                    ++spherePixels;
                }
            }
        QVERIFY2(left > 100, qPrintable(QString("%1 / %2").arg(left).arg(right)));
        QVERIFY2(left > right * 4, qPrintable(QString("%1 / %2").arg(left).arg(right)));
        QVERIFY(spherePixels > 100);
        QVERIFY2(sphereDiff / spherePixels < 2.0, qPrintable(QString::number(sphereDiff / spherePixels)));
    }

    void shadowFixturePointAndSun()
    {
        // A 2D map and a cube map in one shader: slot 0 the sun, slot 1 the
        // bulb.
        ViewLight sunLight = sun();
        sunLight.intensity = 1.5f;
        ViewLight bulbLight = bulb();
        bulbLight.position = QVector3D(2.5f, 2.5f, -1.5f);
        viewer->setModel("cube");
        viewer->setLights({sunLight, bulbLight});
        viewer->setFloor(floorUnder(-1.0f));
        viewer->setCamera({-30, 25, 9, {0, -0.5f, 0}, 45});
        ViewSettings s;
        s.background = ViewSettings::Background::Transparent;
        s.environmentIntensity = 0.3f;
        viewer->setViewSettings(s);
        const QImage image = viewer->renderImage(QSize(160, 120), 2);
        resetScene();
        compareWithReference(image, "point-and-sun");
    }

    void shadowFixtureDisplacedPlane()
    {
        // The depth pass displaces like the visible mesh: ridges of a height
        // map shadow the plane itself under a low sun.
        viewer->makeCurrent();
        QImage stripes(64, 64, QImage::Format_RGBA8888);
        for (int y = 0; y < 64; ++y)
            for (int x = 0; x < 64; ++x) {
                const int v = (x / 8) % 2 ? 255 : 0;
                stripes.setPixelColor(x, y, QColor(v, v, v));
            }
        QOpenGLTexture height(stripes);
        height.setMinMagFilters(QOpenGLTexture::Nearest, QOpenGLTexture::Nearest);
        viewer->doneCurrent();

        ViewLight low = sun();
        // 45 degrees: each ridge (0.4 high) shades most of the next groove
        // (0.5 wide), not all of it.
        low.direction = QVector3D(1.0f, -1.0f, 0.0f).normalized();
        viewer->setModel("plane_xz");
        viewer->setHeightTexture(height.textureId());
        viewer->setHeightScale(0.4f);
        viewer->setLights({low});
        viewer->setCamera({0, 50, 8, {}, 45});
        ViewSettings s;
        s.background = ViewSettings::Background::Color;
        s.environmentIntensity = 0.2f;
        viewer->setViewSettings(s);
        const QImage image = viewer->renderImage(QSize(160, 120), 2);
        resetScene();
        viewer->setHeightScale(0.1f);
        viewer->makeCurrent();
        height.destroy();
        viewer->doneCurrent();
        compareWithReference(image, "displaced-plane");
    }

    // Spec §C3 (C-3): several objects, each drawn, shadowed and picked.
    void severalObjectsDrawAndPick()
    {
        ViewObject left;
        left.transform.translate(-2.2f, 0, 0);
        left.transform.scale(0.5f);
        ViewObject right = left;
        right.transform.setToIdentity();
        right.transform.translate(2.2f, 0, 0);
        right.transform.scale(0.5f);
        right.modelType = "cube";
        viewer->setObjects({left, right});
        QCOMPARE(viewer->objectCount(), 2);

        ViewSettings s;
        s.background = ViewSettings::Background::Transparent;
        const QSize big(320, 240);
        viewer->setViewSettings(s);
        const QImage image = viewer->renderImage(big, 1);
        auto at = [&](const QVector3D& world) {
            // The default camera looks along +Z from -Z; +X is on the left.
            QMatrix4x4 view;
            view.lookAt(QVector3D(0, 0, -7), QVector3D(), QVector3D(0, 1, 0));
            QMatrix4x4 proj;
            proj.perspective(45, big.width() / float(big.height()), 0.1f, 100);
            const QVector3D ndc = (proj * view).map(world);
            return QPoint(int((ndc.x() * 0.5f + 0.5f) * big.width()),
                          int((0.5f - ndc.y() * 0.5f) * big.height()));
        };
        const QPoint leftPx = at({-2.2f, 0, 0});
        const QPoint rightPx = at({2.2f, 0, 0});
        QCOMPARE(image.pixelColor(leftPx).alpha(), 255);
        QCOMPARE(image.pixelColor(rightPx).alpha(), 255);
        QCOMPARE(image.pixelColor(big.width() / 2, big.height() / 2).alpha(), 0); // between

        // Picking says which (in widget pixels: the view is 320 x 240).
        viewer->resize(big);
        QCOMPARE(viewer->pickAt(leftPx).index, 0);
        QCOMPARE(viewer->pickAt(rightPx).index, 1);
        QCOMPARE(viewer->pickAt(QPoint(big.width() / 2, big.height() / 2)).object, 0);

        // Hidden, it isn't drawn or picked, and the other keeps its index.
        left.visible = false;
        viewer->setObjects({left, right});
        QCOMPARE(viewer->pickAt(leftPx).object, 0);
        QCOMPARE(viewer->pickAt(rightPx).index, 1);
        QCOMPARE(viewer->renderImage(big, 1).pixelColor(leftPx).alpha(), 0);

        viewer->setObjects({ViewObject()});
        resetScene();
    }

    // Drawn in tiles (a GPU with small limits), a render is the same image.
    void tiledRenderMatchesOneTile()
    {
        ViewSettings s;
        s.background = ViewSettings::Background::Gradient;
        viewer->setViewSettings(s);
        viewer->setLights({sun()});
        viewer->setFloor(floorUnder(-2.1f));
        const QSize out(200, 150);
        const QImage whole = viewer->renderImage(out, 2);
        QCOMPARE(viewer->lastRenderTiles(), 1);

        viewer->setMaxRenderTile(96); // 400 x 300 internal: 5 x 4 tiles of 96
        int calls = 0;
        const QImage tiled = viewer->renderImage(out, 2, false, false, [&](int done, int total) {
            ++calls;
            return done <= total;
        });
        viewer->setMaxRenderTile(0);
        QCOMPARE(viewer->lastRenderTiles(), 20);
        QCOMPARE(calls, 20);
        QCOMPARE(tiled.size(), out);

        int off = 0;
        for (int y = 0; y < out.height(); ++y)
            for (int x = 0; x < out.width(); ++x) {
                const QColor a = whole.pixelColor(x, y);
                const QColor b = tiled.pixelColor(x, y);
                const int d = qMax(qMax(qAbs(a.red() - b.red()), qAbs(a.green() - b.green())),
                                   qMax(qAbs(a.blue() - b.blue()), qAbs(a.alpha() - b.alpha())));
                off += d > 3;
            }
        QVERIFY2(off < out.width() * out.height() / 500, qPrintable(QString::number(off)));
        resetScene();
    }

    void sixteenBitRenders()
    {
        ViewSettings s;
        s.background = ViewSettings::Background::Gradient;
        viewer->setViewSettings(s);
        const QImage eight = viewer->renderImage(size, 2);
        const QImage deep = viewer->renderImage(size, 2, false, true);
        QCOMPARE(deep.format(), QImage::Format_RGBA64);
        QCOMPARE(deep.size(), size);
        // The same picture, with more steps: a gradient has values between
        // the 8-bit ones.
        const QImage down = deep.convertToFormat(QImage::Format_RGBA8888);
        int maxDiff = 0;
        QSet<quint16> levels;
        for (int y = 0; y < size.height(); ++y) {
            levels.insert(reinterpret_cast<const quint16*>(deep.constScanLine(y))[0]);
            for (int x = 0; x < size.width(); ++x) {
                const QColor a = eight.pixelColor(x, y);
                const QColor b = down.pixelColor(x, y);
                maxDiff = qMax(maxDiff, qMax(qAbs(a.red() - b.red()), qAbs(a.alpha() - b.alpha())));
            }
        }
        QVERIFY(maxDiff <= 1);
        bool between = false;
        for (quint16 v : levels)
            between |= v % 257 != 0;
        QVERIFY(between);
    }

    // Spec M7 gate: a 4K render with 4x supersampling works on a GPU whose
    // largest texture is small (here 2048: 15360 x 8640 drawn in 40 tiles).
    void fourKWithFourTimesSupersamplingThroughTiles()
    {
        ViewSettings s;
        s.background = ViewSettings::Background::Blurred;
        viewer->setViewSettings(s);
        viewer->setLights({sun()});
        viewer->setFloor(floorUnder(-2.1f));
        viewer->setMaxRenderTile(2048);
        const QSize uhd(3840, 2160);
        QElapsedTimer timer;
        timer.start();
        const QImage image = viewer->renderImage(uhd, 4);
        const qint64 ms = timer.elapsed();
        viewer->setMaxRenderTile(0);
        QVERIFY(!image.isNull());
        QCOMPARE(image.size(), uhd);
        QCOMPARE(viewer->lastRenderTiles(), 8 * 5);
        qInfo() << "4K x4 in" << viewer->lastRenderTiles() << "tiles:" << ms << "ms";
        // The sphere in the middle, lit; the background around it.
        const QColor centre = image.pixelColor(uhd.width() / 2, uhd.height() / 2);
        QVERIFY(centre.red() + centre.green() + centre.blue() > 60);
        QCOMPARE(image.pixelColor(10, 10).alpha(), 255);

        // Cancelled part-way: nothing.
        int calls = 0;
        viewer->setMaxRenderTile(64);
        const QImage cancelled = viewer->renderImage(QSize(256, 256), 2, false, false,
                                                     [&](int, int) { return ++calls < 3; });
        viewer->setMaxRenderTile(0);
        QVERIFY(cancelled.isNull());
        QCOMPARE(calls, 3);
        resetScene();
    }
};

int main(int argc, char** argv)
{
    // As the app sets up GL (main.cpp).
    QCoreApplication::setAttribute(Qt::AA_ShareOpenGLContexts);
    // Same as the app (main.cpp): 3.2 core with reset notification.
    QSurfaceFormat::setDefaultFormat(glformat::core32());
    QApplication app(argc, argv);
    TestViewer3D test;
    return QTest::qExec(&test, argc, argv);
}

#include "tst_viewer3d.moc"
