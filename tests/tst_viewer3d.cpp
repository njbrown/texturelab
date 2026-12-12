// The 3D view's offscreen pipeline (spec §C4/§C5.4): captures are
// deterministic, backgrounds composite as picked, and alpha is right on a
// transparent background.
#include <QApplication>
#include <QSurfaceFormat>
#include <QtTest>

#include "viewer3d.h"

class TestViewer3D : public QObject {
    Q_OBJECT

    Viewer3D* viewer = nullptr;
    const QSize size{96, 72};

    QImage render(const ViewSettings& settings, int supersampling = 1, bool opaque = false)
    {
        viewer->setViewSettings(settings);
        return viewer->renderImage(size, supersampling, opaque);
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
};

int main(int argc, char** argv)
{
    // As the app sets up GL (main.cpp).
    QCoreApplication::setAttribute(Qt::AA_ShareOpenGLContexts);
    QSurfaceFormat format;
    format.setProfile(QSurfaceFormat::CoreProfile);
    format.setVersion(3, 2);
    QSurfaceFormat::setDefaultFormat(format);
    QApplication app(argc, argv);
    TestViewer3D test;
    return QTest::qExec(&test, argc, argv);
}

#include "tst_viewer3d.moc"
