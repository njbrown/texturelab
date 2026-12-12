#include "catalogservice.h"
#include "mainwindow.h"
#include "systeminfo.h"
#include "telemetry.h"
#include "thememanager.h"
#include "update/updatechecker.h"
#include "version.h"

#include <QApplication>
#include <QFileInfo>
#include <QIcon>
#include <QSurfaceFormat>
#include <QThread>

#include <cstdio>
#include <cstdlib>
#include <cstring>

// Hints that a dedicated GPU should be used whenever possible
// https://stackoverflow.com/a/39047129/991834
#ifdef Q_OS_WIN
extern "C" {
__declspec(dllexport) unsigned long NvOptimusEnablement = 0x00000001;
__declspec(dllexport) int AmdPowerXpressRequestHighPerformance = 1;
}
#endif

// Forward qWarning/qCritical as Sentry breadcrumbs; qFatal as a captured event
// so we get context before Crashpad's abort handler fires.
static void qtMessageHandler(QtMsgType type, const QMessageLogContext& /*ctx*/,
                             const QString& msg)
{
    switch (type) {
    case QtDebugMsg:
        break;
    case QtInfoMsg:
        Telemetry::breadcrumb("qt.info", msg.toStdString());
        break;
    case QtWarningMsg:
        Telemetry::breadcrumb("qt.warning", msg.toStdString());
        break;
    case QtCriticalMsg:
        Telemetry::breadcrumb("qt.critical", msg.toStdString());
        break;
    case QtFatalMsg:
        Telemetry::captureException("qFatal: " + msg.toStdString());
        // Allow default abort() so Crashpad captures the minidump
        abort();
    }
}

#if defined(_MSC_VER)
#define TL_NOINLINE __declspec(noinline)
#else
#define TL_NOINLINE __attribute__((noinline))
#endif

#ifdef TEXTURELAB_CRASH_TEST_HOOK
// Deliberately dereference a null pointer so Crashpad captures a minidump.
// Kept in a named, non-inlined function so the symbolicated Sentry stack trace
// shows a recognizable frame. Triggered only via the --sentry-crash-test flag,
// which only exists in builds configured with -DTEXTURELAB_CRASH_TEST_HOOK=ON.
TL_NOINLINE static void sentryCrashTest()
{
    volatile int* p = nullptr;
    *p = 0xC0FFEE;
}
#endif

// Force a consistent dark theme on every platform, independent of the host
// system theme. Loads the design-token theme (Fusion + dark palette + app
// stylesheet) from resources so it works even in a minimal Linux AppImage that
// has no desktop theme plugin — which is why CI builds otherwise render in light
// mode. See src/theme/ and UI_DESIGN_SYSTEM_PRD.md.
static void applyDarkTheme(QApplication& app)
{
    ThemeManager& tm = ThemeManager::instance();
    tm.loadFromResource(":/themes/dark.json");
    tm.setStyleSheetTemplate(":/qss/app.qss");
    tm.setAdsStyleSheetTemplate(":/qss/ads.qss"); // applied to the dock manager by MainWindow
    tm.applyToApplication(app);
}

int main(int argc, char* argv[])
{
    // Read the stored answer before constructing QApplication. Off until the
    // consent prompt has actually been answered — the launcher puts it up on
    // first run and turns collection on from there if the answer is yes.
    bool crashReportingEnabled = Telemetry::isAllowed();

#ifdef TEXTURELAB_CRASH_TEST_HOOK
    bool crashTest = false;
    for (int i = 1; i < argc; ++i) {
        if (std::strcmp(argv[i], "--sentry-crash-test") == 0)
            crashTest = true;
    }
    // A fresh CI runner has no stored consent, so without this the test
    // crash is never uploaded.
    if (crashTest)
        crashReportingEnabled = true;
#endif

    // Init Sentry before QApplication; resolves paths via Qt helpers after
    // QCoreApplication is available (handler_path needs applicationDirPath).
    // We pass a temporary QCoreApplication for path resolution, then tear it
    // down before the real QApplication is constructed.
    //
    // Actually: sentry_options_set_handler_path / database_path only need the
    // strings — we can derive them from argv[0] or defer to after QApplication.
    // Simplest: init Sentry after QApplication (Crashpad handler is separate
    // process anyway so it doesn't need QApplication to be alive).

    QCoreApplication::setAttribute(Qt::AA_ShareOpenGLContexts);
    QCoreApplication::setAttribute(Qt::AA_UseDesktopOpenGL);

    QSurfaceFormat format;
    format.setProfile(QSurfaceFormat::CoreProfile);
    format.setVersion(3, 2);
    QSurfaceFormat::setDefaultFormat(format);

    QApplication a(argc, argv);
    a.setOrganizationName("texturelab");
    a.setApplicationName("texturelab");

    // The build's identity, from CMake (version, channel) and version.h (commit
    // count, hash). applicationVersion() carries the display identifier, e.g.
    // "0.4.0-beta-039faa9"; the update checker gets the separate fields, since
    // it orders by them and never by the string.
    appversion::Build build;
    build.version = QStringLiteral(TEXTURELAB_VERSION);
    build.channel = QStringLiteral(TEXTURELAB_CHANNEL);
    build.number = TEXTURELAB_BUILD_NUMBER;
    build.commit = QStringLiteral(TEXTURELAB_BUILD_HASH);
    UpdateChecker::setCurrentBuild(build);
    a.setApplicationVersion(build.identifier());
    a.setWindowIcon(QIcon(":/icons/logo.png"));
    // Wayland ignores setWindowIcon; compositors resolve the icon from the
    // installed desktop entry (packaging/linux/texturelab.desktop) instead.
    a.setDesktopFileName("texturelab");

    // Consistent dark UI on every platform, regardless of the host system theme.
    applyDarkTheme(a);

    // Print the version and exit. Runs after QApplication and the theme are up,
    // so the release workflow uses it as a smoke test of a packaged build: it
    // proves the Qt libraries, platform plugin and resources all load.
    for (int i = 1; i < argc; ++i) {
        if (std::strcmp(argv[i], "--version") == 0) {
            std::printf("texturelab %s (build %d)\n", qPrintable(a.applicationVersion()),
                        build.number);
            std::fflush(stdout);
            return 0;
        }
    }

    // Theme hot-reload: live-reloads the theme from the on-disk source files
    // (resources/…) on save, so colors and QSS can be tuned without rebuilding.
    // ON BY DEFAULT in Debug builds (TEXTURELAB_DEV_BUILD); off in Release.
    // `--dev-theme` forces it on in any build; `--no-dev-theme` forces it off.
    bool devTheme = false;
#ifdef TEXTURELAB_DEV_BUILD
    devTheme = true;
#endif
    for (int i = 1; i < argc; ++i) {
        if (std::strcmp(argv[i], "--dev-theme") == 0)
            devTheme = true;
        else if (std::strcmp(argv[i], "--no-dev-theme") == 0)
            devTheme = false;
    }
    if (devTheme) {
#ifdef TEXTURELAB_SOURCE_RESOURCES
        const QString res = QStringLiteral(TEXTURELAB_SOURCE_RESOURCES);
        ThemeManager::instance().enableHotReload(res + "/themes/dark.json",
                                                 res + "/qss/app.qss.in",
                                                 res + "/qss/ads.qss.in");
        qInfo("Theme hot-reload enabled, watching %s", qPrintable(res));
#else
        qWarning("theme hot-reload requested but TEXTURELAB_SOURCE_RESOURCES not compiled in");
#endif
    }

    // Now applicationDirPath() is valid — init Sentry
    Telemetry::init(crashReportingEnabled);

    // Register RAM/CPU/screen/platform context before anything touches OpenGL.
    // The GPU half needs a current context and is registered later, from
    // TextureRenderer::setup(); this half has to already be on the scope in
    // case we die during GL init itself.
    SystemInfo::reportSystemContext();

    // Launcher index + thumbnail cache. Failure is not fatal: the app runs
    // normally without them, it just has nothing to show in the launcher.
    // Seeds from the legacy recent-files list on first run (LAUNCHER_PRD.md §1.1).
    if (CatalogService::instance().init())
        CatalogService::instance().reconcileAsync();

#ifdef TEXTURELAB_CRASH_TEST_HOOK
    // Crash-test hook for verifying Sentry symbolication end-to-end.
    // Must run after Telemetry::init so the crash handler is armed.
    if (crashTest) {
        // Give the SDK's network transport a moment to spin up before we
        // crash, so the crash isn't racing SDK startup.
        QThread::sleep(4);
        sentryCrashTest();
    }
#endif

    // Install message handler after Sentry is up so breadcrumbs are captured
    qInstallMessageHandler(qtMessageHandler);

    MainWindow w;

    // The launcher comes up first and MainWindow stays hidden until something
    // is opened or created. Constructing it here is unavoidable — it owns the
    // renderer and the dock layout — but not showing it keeps the empty editor
    // off screen behind the launcher. `--no-launcher` skips straight to the
    // editor, which is what you want when iterating on the editor itself.
    bool useLauncher = true;
    for (int i = 1; i < argc; ++i) {
        if (std::strcmp(argv[i], "--no-launcher") == 0)
            useLauncher = false;
    }

    // A texture to open straight away: a path (as a file manager passes it),
    // or `--example <Name>` for a bundled example. Either skips the launcher.
    QString openPath;
    QString openExampleName;
    for (int i = 1; i < argc; ++i) {
        if (std::strcmp(argv[i], "--example") == 0 && i + 1 < argc)
            openExampleName = QString::fromLocal8Bit(argv[++i]);
        else if (argv[i][0] != '-' && QFileInfo(QString::fromLocal8Bit(argv[i])).isFile())
            openPath = QString::fromLocal8Bit(argv[i]);
    }
    if (!openPath.isEmpty() || !openExampleName.isEmpty())
        useLauncher = false;

    if (useLauncher) {
        w.showLauncher();
    }
    else {
        w.show();
        w.showMaximized();
        if (!openPath.isEmpty())
            w.openProjectFromPath(QFileInfo(openPath).absoluteFilePath());
        else if (!openExampleName.isEmpty() && !w.openExample(openExampleName))
            qWarning("No example named \"%s\"", qPrintable(openExampleName));
    }

    int ret = a.exec();

    // Close the catalog databases here, while Qt's SQL layer is still alive.
    // Leaving it to static destruction crashes on exit (see instance()).
    if (!CatalogService::instance().shutdown()) {
        // A reconcile is stuck (e.g. a stat on a dead network mount). Normal
        // teardown would block in QThreadPool's destructor or race it, so
        // leave now; the OS reclaims everything.
        Telemetry::close();
        std::_Exit(ret);
    }

    Telemetry::close();
    return ret;
}
