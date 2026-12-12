// texturelab-render: renders a .tlab or .texture file headlessly and writes
// PNGs.
//
//   texturelab-render <file> --out <dir> [--res N] [--nodes] [--migrate]
//   texturelab-render <file> --write-tlab <out.tlab> [--migrate]
//
// --write-tlab saves the file as a .tlab package with the app's own writer
// (converting a legacy .texture), and renders only if --out is given too.
//
// Writes one <channel>.png per assigned texture channel (albedo.png,
// normal.png, ...). --nodes also writes every node as <nodeId>.png. The file
// is rendered with the library version it was saved with, as the Examples
// menu does; --migrate upgrades it to the current library first, as answering
// "Yes" to the upgrade prompt does.
//
// Used by the desktop/web parity check (scripts/parity.sh) and for golden
// images. Exit codes: 0 ok, 1 usage, 2 load failure, 3 render timeout,
// 4 nodes were skipped on load (the images are still written).

#include "graphics/texturerenderer.h"
#include "libraries/libraryversionmigrator.h"
#include "models.h"
#include "project.h"
#include "package/tlab.h"

#include <QCommandLineParser>
#include <QDir>
#include <QElapsedTimer>
#include <QEventLoop>
#include <QFile>
#include <QGuiApplication>
#include <QImage>
#include <QJsonDocument>
#include <QJsonObject>
#include <QSaveFile>
#include <QSurfaceFormat>
#include <QTimer>

#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <thread>

static QString channelName(TextureChannel channel)
{
    switch (channel) {
    case TextureChannel::Albedo:    return "albedo";
    case TextureChannel::Normal:    return "normal";
    case TextureChannel::Metalness: return "metalness";
    case TextureChannel::Roughness: return "roughness";
    case TextureChannel::Height:    return "height";
    case TextureChannel::Alpha:     return "alpha";
    case TextureChannel::AO:        return "ao";
    default:                        return QString();
    }
}

int main(int argc, char* argv[])
{
    // Same context setup as the app (main.cpp): a 3.2 core context shared
    // with the global share context.
    QCoreApplication::setAttribute(Qt::AA_ShareOpenGLContexts);
    QSurfaceFormat format;
    format.setProfile(QSurfaceFormat::CoreProfile);
    format.setVersion(3, 2);
    QSurfaceFormat::setDefaultFormat(format);

    QGuiApplication app(argc, argv);
    // Recorded as appVersion in packages written with --write-tlab.
    QCoreApplication::setApplicationVersion(QStringLiteral(TEXTURELAB_VERSION));
    // Keep the render worker's per-node debug chatter out of the output.
    qSetMessagePattern("%{if-warning}%{message}%{endif}%{if-critical}%{message}%{endif}%{if-fatal}%{message}%{endif}");

    QCommandLineParser parser;
    parser.setApplicationDescription("Render a TextureLab .texture file to PNGs.");
    parser.addHelpOption();
    parser.addPositionalArgument("file", "The .texture file to render.");
    QCommandLineOption outOpt("out", "Directory to write PNGs to.", "dir");
    QCommandLineOption resOpt("res", "Resolution (power of two, 32..4096). Default: the file's own.", "N");
    QCommandLineOption nodesOpt("nodes", "Also write every node as <nodeId>.png.");
    QCommandLineOption migrateOpt("migrate", "Upgrade to the current node library before rendering.");
    QCommandLineOption timeoutOpt("timeout", "Seconds to wait for the render. Default 120.", "s", "120");
    QCommandLineOption writeTlabOpt("write-tlab", "Save the file as a .tlab package.", "file");
    QCommandLineOption textureOpt("texture", "Render this texture of a .tlab (id or name). Default: its entry texture.", "id");
    parser.addOptions({outOpt, resOpt, nodesOpt, migrateOpt, timeoutOpt, writeTlabOpt, textureOpt});
    parser.process(app);

    const QStringList args = parser.positionalArguments();
    if (args.size() != 1 || (!parser.isSet(outOpt) && !parser.isSet(writeTlabOpt))) {
        std::fprintf(stderr, "usage: texturelab-render <file.texture> --out <dir> [--res N] [--nodes] [--migrate]\n");
        return 1;
    }

    auto read = tlab::readFile(args[0]);
    if (!read.ok) {
        std::fprintf(stderr, "can't open %s: %s\n", qPrintable(args[0]),
                     qPrintable(read.error));
        return 2;
    }

    if (parser.isSet(migrateOpt)) {
        for (auto& t : read.textures) {
            LibraryVersionMigrator migrator(t.graph);
            if (migrator.needsMigration())
                t.graph = migrator.migrate();
        }
    }

    QStringList skipped;
    auto document = Project::loadDocument(read, &skipped);
    document->name = QFileInfo(args[0]).completeBaseName();
    auto project = document->entryTexture();
    if (parser.isSet(textureOpt)) {
        const QString wanted = parser.value(textureOpt);
        project = document->textureById(wanted);
        for (const auto& t : document->textures)
            if (!project && t->name == wanted)
                project = t;
    }
    if (!project) {
        std::fprintf(stderr, "failed to load %s\n", qPrintable(args[0]));
        return 2;
    }
    if (read.name.isEmpty())
        project->name = document->name;

    if (parser.isSet(writeTlabOpt)) {
        const QString outPath = parser.value(writeTlabOpt);
        auto written = tlab::write(*document, QByteArray(),
                                   QCoreApplication::applicationVersion());
        QSaveFile out(outPath);
        if (!written.ok || !out.open(QIODevice::WriteOnly) ||
            out.write(written.bytes) < 0 || !out.commit()) {
            std::fprintf(stderr, "can't write %s: %s\n", qPrintable(outPath),
                         qPrintable(written.ok ? out.errorString() : written.error));
            return 2;
        }
        if (!parser.isSet(outOpt))
            return skipped.isEmpty() ? 0 : 4;
    }
    if (parser.isSet(resOpt)) {
        const int res = parser.value(resOpt).toInt();
        if (res < 32 || res > 4096 || (res & (res - 1)) != 0) {
            std::fprintf(stderr, "--res must be a power of two in 32..4096\n");
            return 1;
        }
        project->textureWidth = res;
        project->textureHeight = res;
    }

    TextureRenderer renderer;
    renderer.setProject(project);

    QElapsedTimer timer;
    timer.start();
    const qint64 timeoutMs = parser.value(timeoutOpt).toLongLong() * 1000;

    // The timeout below only fires while the event loop runs. If a GL call
    // blocks the GUI thread (a driver deadlock, say), nothing would ever
    // return, so a watchdog thread ends the process instead of letting CI
    // hang. It allows extra time for reading back and writing the images.
    std::thread([timeoutMs]() {
        std::this_thread::sleep_for(std::chrono::milliseconds(timeoutMs + 60000));
        std::fprintf(stderr, "render hung: no progress after %llds, exiting\n",
                     (long long)(timeoutMs / 1000 + 60));
        std::_Exit(3);
    }).detach();

    // The renderer works through the graph one node per worker round trip,
    // driven by its own signals; just spin the event loop until it's done.
    renderer.update();
    QEventLoop loop;
    QTimer poll;
    QObject::connect(&poll, &QTimer::timeout, &loop, [&]() {
        if (renderer.isRenderComplete() || timer.elapsed() > timeoutMs)
            loop.quit();
    });
    poll.start(10);
    loop.exec();
    if (!renderer.isRenderComplete()) {
        std::fprintf(stderr, "render timed out after %llds; unfinished nodes:\n",
                     (long long)(timeoutMs / 1000));
        for (const auto& node : project->nodes)
            if (node->isDirty || !node->texture)
                std::fprintf(stderr, "  %s (%s)%s\n", qPrintable(node->id),
                             qPrintable(node->typeName),
                             node->texture ? "" : " no texture");
        return 3;
    }

    QDir outDir(parser.value(outOpt));
    outDir.mkpath(".");

    int written = 0;
    for (auto it = project->textureChannels.begin();
         it != project->textureChannels.end(); ++it) {
        const QString name = channelName(it.key());
        auto node = project->getNodeById(it.value());
        if (name.isEmpty() || !node)
            continue;
        QImage image = renderer.readNodeImage(node);
        if (image.isNull() || !image.save(outDir.filePath(name + ".png"))) {
            std::fprintf(stderr, "couldn't write %s\n", qPrintable(name));
            return 2;
        }
        written++;
    }
    if (parser.isSet(nodesOpt)) {
        for (const auto& node : project->nodes) {
            QImage image = renderer.readNodeImage(node);
            if (!image.isNull() && image.save(outDir.filePath(node->id + ".png")))
                written++;
        }
    }

    std::printf("%s: %d images, %d nodes, %dx%d, %lld ms\n",
                qPrintable(QFileInfo(args[0]).fileName()), written,
                int(project->nodes.size()), project->textureWidth,
                project->textureHeight, (long long)timer.elapsed());

    if (!skipped.isEmpty()) {
        skipped.removeDuplicates();
        std::fprintf(stderr, "skipped unknown nodes: %s\n",
                     qPrintable(skipped.join(", ")));
        return 4;
    }
    return 0;
}
