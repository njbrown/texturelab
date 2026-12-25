// texturelab-render: renders a .tlab or .texture file headlessly and writes
// PNGs.
//
//   texturelab-render <file> --out <dir> [--res N] [--nodes] [--raw]
//                     [--all-textures] [--migrate]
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
// --raw also writes every node's texture as it is on the GPU, RGBA32F, to
// <nodeId>.f32: the render refactor's gate is zero difference in those
// (scripts/pixel-baseline.sh). --all-textures renders every texture of the
// file, each into <dir>/texture<N>/ (N its position in the file).
//
//   texturelab-render --make-every-node v1|v2|v3|v4 <out.tlab>
//
// writes a fixture with one of every node of a library, each input fed from
// a few generators (tests/fixtures/render).
//
// Used by the desktop/web parity check (scripts/parity.sh) and for golden
// images. Exit codes: 0 ok, 1 usage, 2 load failure, 3 render timeout,
// 4 nodes were skipped on load (the images are still written).

#include "graphics/texturerenderer.h"
#include "libraries/library.h"
#include "libraries/libraryversionmigrator.h"
#include "libraries/libversion.h"
#include "document.h"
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
#include <glformat.h>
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
    QSurfaceFormat::setDefaultFormat(glformat::core32());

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
    QCommandLineOption everyOpt("make-every-node", "Write a .tlab with one of every node of a library.", "version");
    QCommandLineOption rawOpt("raw", "Also write every node's RGBA32F texture as <nodeId>.f32.");
    QCommandLineOption allOpt("all-textures", "Render every texture, each into <dir>/texture<N>/.");
    QCommandLineOption textureOpt("texture", "Render this texture of a .tlab (id or name). Default: its entry texture.", "id");
    parser.addOptions({outOpt, resOpt, nodesOpt, migrateOpt, timeoutOpt, writeTlabOpt, textureOpt,
                       rawOpt, allOpt, everyOpt});
    parser.process(app);

    if (parser.isSet(everyOpt)) {
        const QString version = parser.value(everyOpt);
        const QStringList versions{"v1", "v2", "v3", "v4"};
        if (!versions.contains(version) || parser.positionalArguments().size() != 1) {
            std::fprintf(stderr, "usage: texturelab-render --make-every-node v1|v2|v3|v4 <out.tlab>\n");
            return 1;
        }
        Library* library = libraryForVersion(LibVersion(versions.indexOf(version)));
        auto texture = TextureProject::createEmpty(library);
        texture->libraryVersion = version;
        texture->name = "Every node " + version;
        texture->textureWidth = texture->textureHeight = 256;
        texture->randomSeed = 7;
        // Generators: nodes without inputs, noise first, so every filter
        // gets a varied, distinct signal on each input.
        QStringList generators;
        for (const auto& name : library->items.keys()) {
            auto probe = library->createNode(name);
            if (probe->inputs.isEmpty() && name != "image" && name != "output")
                generators << name;
        }
        std::stable_sort(generators.begin(), generators.end(), [](const QString& a, const QString& b) {
            return a.contains("noise") && !b.contains("noise");
        });
        generators = generators.mid(0, 3);
        int seed = 1;
        QList<TextureNodePtr> sources;
        for (const auto& name : generators) {
            auto node = library->createNode(name);
            node->id = "src_" + name;
            node->randomSeed = seed++;
            texture->addNode(node);
            sources << node;
        }
        int x = 0;
        for (const auto& name : library->items.keys()) {
            auto node = library->createNode(name);
            node->id = "n_" + name;
            node->randomSeed = seed++;
            node->pos = QVector2D(x++ * 200, 300);
            texture->addNode(node);
            for (int i = 0; i < node->inputs.size() && !sources.isEmpty(); ++i)
                texture->addConnection(sources[i % sources.size()], node, node->inputs[i]);
        }
        auto document = TextureDocument::wrap(texture);
        auto written = tlab::write(*document, QByteArray(), QCoreApplication::applicationVersion());
        QSaveFile out(parser.positionalArguments().first());
        if (!written.ok || !out.open(QIODevice::WriteOnly) || out.write(written.bytes) < 0 ||
            !out.commit()) {
            std::fprintf(stderr, "can't write: %s\n", qPrintable(written.error));
            return 2;
        }
        std::printf("%s: %d nodes\n", qPrintable(version), int(texture->nodes.size()));
        return 0;
    }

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

    // As the app: a newer TextureLab's library would lose its unknown nodes.
    for (const auto& t : read.textures) {
        const QString version = t.graph["libraryVersion"].toString();
        if (!version.isEmpty() && !isKnownLibVersionString(version)) {
            std::fprintf(stderr, "can't open %s: it needs a newer TextureLab (node library %s)\n",
                         qPrintable(args[0]), qPrintable(version));
            return 2;
        }
    }

    if (parser.isSet(migrateOpt)) {
        for (auto& t : read.textures) {
            if (t.isShader)
                continue; // no node library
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
    int res = 0;
    if (parser.isSet(resOpt)) {
        res = parser.value(resOpt).toInt();
        if (res < 32 || res > 4096 || (res & (res - 1)) != 0) {
            std::fprintf(stderr, "--res must be a power of two in 32..4096\n");
            return 1;
        }
    }
    const bool all = parser.isSet(allOpt);
    QList<TextureProjectPtr> projects;
    if (all) {
        for (const auto& t : document->textures)
            projects << t;
    }
    else
        projects << project;
    for (const auto& p : projects)
        if (res) {
            p->textureWidth = res;
            p->textureHeight = res;
        }

    TextureRenderer renderer;
    renderer.setTextures(document->textures);

    QElapsedTimer timer;
    timer.start();
    const qint64 timeoutMs = parser.value(timeoutOpt).toLongLong() * 1000;

    // The timeout below only fires while the event loop runs. If a GL call
    // blocks the GUI thread (a driver deadlock, say), nothing would ever
    // return, so a watchdog thread ends the process instead of letting CI
    // hang. It allows extra time for reading back and writing the images.
    std::thread([timeoutMs, count = projects.size()]() {
        std::this_thread::sleep_for(std::chrono::milliseconds(timeoutMs * count + 60000));
        std::fprintf(stderr, "render hung: no progress after %llds, exiting\n",
                     (long long)(timeoutMs * count / 1000 + 60));
        std::_Exit(3);
    }).detach();

    for (const auto& current : projects) {
        timer.restart();
        renderer.setProject(current);
        // The renderer works through the graph driven by its own signals;
        // just spin the event loop until it's done.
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
            for (const auto& id : renderer.unfinishedNodes())
                std::fprintf(stderr, "  %s\n", qPrintable(id));
            return 3;
        }

        QDir outDir(parser.value(outOpt));
        // By position: a legacy file's texture gets a new id on every load.
        if (all)
            outDir.setPath(outDir.filePath(QString("texture%1").arg(projects.indexOf(current))));
        outDir.mkpath(".");

        int written = 0;
        for (auto it = current->textureChannels.begin();
             it != current->textureChannels.end(); ++it) {
            const QString name = channelName(it.key());
            auto node = current->getNodeById(it.value().node);
            if (name.isEmpty() || !node)
                continue;
            QImage image = renderer.readNodeImage(node, it.value().port);
            if (image.isNull() || !image.save(outDir.filePath(name + ".png"))) {
                std::fprintf(stderr, "couldn't write %s\n", qPrintable(name));
                return 2;
            }
            written++;
        }
        if (parser.isSet(nodesOpt) || parser.isSet(rawOpt)) {
            for (const auto& node : current->nodes) {
                if (parser.isSet(nodesOpt)) {
                    QImage image = renderer.readNodeImage(node);
                    if (!image.isNull() && image.save(outDir.filePath(node->id + ".png")))
                        written++;
                }
                if (parser.isSet(rawOpt)) {
                    const QByteArray raw = renderer.readNodePixels(node);
                    QFile f(outDir.filePath(node->id + ".f32"));
                    if (!raw.isEmpty() && f.open(QIODevice::WriteOnly) && f.write(raw) == raw.size())
                        written++;
                }
            }
        }

        std::printf("%s%s: %d images, %d nodes, %dx%d, %lld ms\n",
                    qPrintable(QFileInfo(args[0]).fileName()),
                    all ? qPrintable(" [" + current->textureId + "]") : "", written,
                    int(current->nodes.size()), current->textureWidth,
                    current->textureHeight, (long long)timer.elapsed());
    }

    if (!skipped.isEmpty()) {
        skipped.removeDuplicates();
        std::fprintf(stderr, "skipped unknown nodes: %s\n",
                     qPrintable(skipped.join(", ")));
        return 4;
    }
    return 0;
}
