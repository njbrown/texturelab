#include "graphwidget.h"
#include "../undo/cleanupinstancecommand.h"
#include <QToolTip>
#include "../graphinputnode.h"
#include "projectpanel.h"
#include "../package/assetstore.h"
#include "../undo/propertychangecommand.h"
#include "../props.h"
#include "../clipboard.h"
#include "../undo/undocommands.h"
#include "../graphnodes.h"
#include "../document.h"
#include "../project.h"
#include "../textureinstancenode.h"
#include "../shadertexture.h"
#include "../shaderconvert.h"
#include "../undo/convertshadercommand.h"
#include "../undo/extracttexturecommand.h"
#include <QAction>
#include <QActionGroup>
#include <QCursor>
#include <QDragEnterEvent>
#include <QKeyEvent>
#include <QLabel>
#include <QMainWindow>
#include <QMenu>
#include <QMenuBar>
#include <QMessageBox>
#include <QMimeData>
#include <QMouseEvent>
#include <QOpenGLContext>
#include <QSignalBlocker>
#include <QToolBar>
#include <QUuid>

class NoWheelComboBox : public QComboBox {
public:
    using QComboBox::QComboBox;
    void wheelEvent(QWheelEvent* event) override { event->ignore(); }
};

#include "../systeminfo.h"
#include "../telemetry.h"
#include "./graphics/texturerenderer.h"
#include "./models.h"
#include "./utils.h"
#include "graph/comment.h"
#include "graph/frame.h"
#include "graph/scene.h"
#include "libraries/library.h"
#include "librarywidget.h"
#include "nodegraph.h"
#include "nodesearchpopup.h"
#include "themedicon.h"

void GraphWidget::syncFrameToScene(const FramePtr& frame)
{
    if (!frame || !scene)
        return;
    auto ngFrame = scene->getFrameById(frame->id);
    if (ngFrame) {
        ngFrame->setTitle(frame->text);
        ngFrame->setColor(frame->color);
    }
}

void GraphWidget::syncCommentToScene(const CommentPtr& comment)
{
    if (!comment || !scene)
        return;
    auto ngComment = scene->getCommentById(comment->id);
    if (ngComment)
        ngComment->setText(comment->text);
}

GraphWidget::GraphWidget() : QMainWindow(nullptr)
{
    graph = new nodegraph::NodeGraph(this);
    this->setCentralWidget(graph);

    this->setAcceptDrops(true);

    setupToolbar();

    // Create search popup
    searchPopup = new NodeSearchPopup(this);
    connect(searchPopup, &NodeSearchPopup::itemSelected, this,
            &GraphWidget::addItemFromSearch);

    // Enable mouse tracking to capture cursor position
    setMouseTracking(true);
    graph->setMouseTracking(true);

    connect(graph, &nodegraph::NodeGraph::connectionAdded,
            [=](nodegraph::ConnectionPtr con) {
                const auto leftNode = con->startPort->node.toStrongRef();
                const auto rightNode = con->endPort->node.toStrongRef();
                if (!leftNode || !rightNode)
                    return;
                auto leftNodeId = leftNode->id();
                auto leftOutput = con->startPort->name;
                auto rightNodeId = rightNode->id();
                auto rightInput = con->endPort->name;
                if (undoStack)
                    undoStack->push(new AddConnectionCommand(
                        project, scene, renderer, leftNodeId, leftOutput,
                        rightNodeId, rightInput));
                else {
                    // addConnection() marks the right node and everything
                    // downstream of it dirty
                    project->addConnection(project->getNodeById(leftNodeId), leftOutput,
                                           project->getNodeById(rightNodeId),
                                           rightInput);
                    renderer->update();
                }
            });

    connect(graph, &nodegraph::NodeGraph::connectionRemoved,
            [=](nodegraph::ConnectionPtr con) {
                const auto leftNode = con->startPort->node.toStrongRef();
                const auto rightNode = con->endPort->node.toStrongRef();
                if (!leftNode || !rightNode)
                    return;
                auto leftNodeId = leftNode->id();
                auto leftOutput = con->startPort->name;
                auto rightNodeId = rightNode->id();
                auto rightInput = con->endPort->name;
                if (undoStack)
                    undoStack->push(new RemoveConnectionCommand(
                        project, scene, renderer, leftNodeId, leftOutput,
                        rightNodeId, rightInput));
                else {
                    // removeConnection() marks the right node and everything
                    // downstream of it dirty
                    project->removeConnection(leftNodeId, rightNodeId,
                                              rightInput);
                    renderer->update();
                }
            });

    connect(graph, &nodegraph::NodeGraph::nodeSelectionChanged,
            [=](nodegraph::NodePtr node) {
                if (!!node) {
                    if (!!project) {
                        auto texNode = project->getNodeById(node->id());
                        emit nodeSelectionChanged(texNode);
                    }
                }
                else {
                    emit nodeSelectionChanged(TextureNodePtr(nullptr));
                }
            });

    connect(graph, &nodegraph::NodeGraph::nodeDoubleClicked,
            [=](nodegraph::NodePtr node) {
                if (!!node) {

                    if (!!project) {
                        auto texNode = project->getNodeById(node->id());
                        // A graph texture used as a node opens (spec §A8).
                        if (auto used = usedGraphOf(texNode)) {
                            emit openTextureRequested(used, texNode->id);
                            return;
                        }
                        emit nodeDoubleClicked(texNode);
                    }
                }
                else {
                    emit nodeDoubleClicked(TextureNodePtr(nullptr));
                }
            });

    connect(graph, &nodegraph::NodeGraph::nodeContextMenuRequested, this,
            &GraphWidget::showNodeMenu);
    connect(graph, &nodegraph::NodeGraph::backgroundContextMenuRequested, this,
            &GraphWidget::showBackgroundMenu);

    connect(
        graph, &nodegraph::NodeGraph::deleteRequested,
        [=](QList<nodegraph::NodePtr> nodes, QList<nodegraph::FramePtr> frames,
            QList<nodegraph::CommentPtr> comments) {
            QList<QString> nodeIds, frameIds, commentIds;
            for (auto& n : nodes)
                nodeIds.append(n->id());
            for (auto& f : frames)
                frameIds.append(f->id());
            for (auto& c : comments)
                commentIds.append(c->id());
            if (undoStack)
                undoStack->push(new DeleteItemsCommand(
                    project, scene, renderer, nodeIds, frameIds, commentIds));
            else {
                // Fallback: direct deletion (no undo)
                for (auto& n : nodes) {
                    scene->removeNode(n);

                    // also drops the node's connections and channel
                    // assignment, marking downstream nodes dirty
                    project->removeNode(n->id());
                }
                for (auto& f : frames) {
                    scene->removeFrame(f);
                    project->frames.remove(f->id());
                }
                for (auto& c : comments) {
                    scene->removeComment(c);
                    project->comments.remove(c->id());
                }
                renderer->update();
            }
            emit nodeSelectionChanged(TextureNodePtr(nullptr));
            emit frameSelectionChanged(FramePtr(nullptr));
            emit commentSelectionChanged(CommentPtr(nullptr));
        });

    connect(graph, &nodegraph::NodeGraph::layoutChanged,
            [=](const nodegraph::LayoutSnapshot& before,
                const nodegraph::LayoutSnapshot& after) {
                if (undoStack)
                    undoStack->push(
                        new MoveItemsCommand(project, scene, before, after));
            });

    connect(graph, &nodegraph::NodeGraph::frameSelectionChanged,
            [=](nodegraph::FramePtr ngFrame) {
                if (!ngFrame || !project) {
                    emit frameSelectionChanged(FramePtr(nullptr));
                    return;
                }
                auto modelFrame = project->frames.value(ngFrame->id());
                emit frameSelectionChanged(modelFrame);
            });

    connect(graph, &nodegraph::NodeGraph::commentSelectionChanged,
            [=](nodegraph::CommentPtr ngComment) {
                if (!ngComment || !project) {
                    emit commentSelectionChanged(CommentPtr(nullptr));
                    return;
                }
                auto modelComment = project->comments.value(ngComment->id());
                emit commentSelectionChanged(modelComment);
            });

    // library = nullptr;

    // Actions rather than plain shortcuts, so the main window's Edit menu can
    // reuse them and display the keys. The widget context keeps them off text
    // fields in the other docks.
    auto makeClipboardAction = [this](const QString& text,
                                      QKeySequence::StandardKey key,
                                      void (GraphWidget::*slot)()) {
        auto action = new QAction(text, this);
        action->setShortcut(key);
        action->setShortcutContext(Qt::WidgetWithChildrenShortcut);
        connect(action, &QAction::triggered, this, slot);
        this->addAction(action);
        return action;
    };

    cutAction = makeClipboardAction("Cut", QKeySequence::Cut,
                                    &GraphWidget::executeCut);
    copyAction = makeClipboardAction("Copy", QKeySequence::Copy,
                                     &GraphWidget::executeCopy);
    pasteAction = makeClipboardAction("Paste", QKeySequence::Paste,
                                      &GraphWidget::executePaste);

    deleteAction = new QAction("Delete", this);
    connect(deleteAction, &QAction::triggered, this,
            [this]() { graph->deleteSelection(); });
}

void GraphWidget::setupToolbar()
{
    auto toolbar = this->addToolBar("Graph");
    toolbar->setMovable(false);

    // Where the texture was opened from (spec §A8): "Wall › Brick".
    breadcrumb = new QLabel();
    breadcrumb->setTextFormat(Qt::RichText);
    breadcrumb->setContentsMargins(4, 0, 8, 0);
    connect(breadcrumb, &QLabel::linkActivated, this,
            [this](const QString& link) { emit breadcrumbClicked(link.toInt()); });
    breadcrumbAction = toolbar->addWidget(breadcrumb);
    breadcrumbAction->setVisible(false);

    toolbar->addWidget(new QLabel("Resolution: "));

    resolutionPicker = new NoWheelComboBox();
    for (int res : {32, 64, 128, 256, 512, 1024, 2048, 4096})
        resolutionPicker->addItem(QString("%1 x %1").arg(res), res);
    resolutionPicker->setCurrentIndex(5); // default: 1024
    resolutionPicker->setEnabled(false);
    toolbar->addWidget(resolutionPicker);

    connect(resolutionPicker, &QComboBox::currentIndexChanged, this,
            [=](int /*index*/) {
                if (!project)
                    return;
                const int previous = project->textureWidth;
                const int res = resolutionPicker->currentData().toInt();
                if (res == previous)
                    return;

                if (!confirmResolutionChange(previous, res)) {
                    QSignalBlocker block(resolutionPicker);
                    const int back = resolutionPicker->findData(previous);
                    if (back >= 0)
                        resolutionPicker->setCurrentIndex(back);
                    return;
                }

                applyResolution(res);
                if (undoStack)
                    undoStack->push(new ProjectSettingCommand(
                        ProjectSettingCommand::Setting::Resolution, previous,
                        res, [this](int v) { applyResolution(v); }));
            });

    toolbar->addSeparator();

    toolbar->addWidget(new QLabel("Seed: "));

    seedInput = new QSpinBox();
    seedInput->setMinimum(0);
    seedInput->setMaximum(99999);
    seedInput->setValue(0);
    seedInput->setEnabled(false);
    toolbar->addWidget(seedInput);

    connect(seedInput, &QSpinBox::valueChanged, this, [=]() {
        if (!project)
            return;
        Telemetry::breadcrumb("ui.seed", "random seed changed",
                              {{"seed", (int64_t)seedInput->value()},
                               {"node_count", (int64_t)project->nodes.size()}});
        const int previous = project->randomSeed;
        const int seed = seedInput->value();
        applySeed(seed);
        if (undoStack)
            undoStack->push(new ProjectSettingCommand(
                ProjectSettingCommand::Setting::RandomSeed, previous, seed,
                [this](int v) { applySeed(v); }));
    });
}

// Applies a project-wide setting to the model and the toolbar (which may be
// showing a different value when called from undo/redo), then re-renders
// everything. The undo stack is cleared on project switch, so `project` is
// always the one the command was recorded against.
void GraphWidget::applyResolution(int res)
{
    if (!project)
        return;
    project->textureWidth = res;
    project->textureHeight = res;
    {
        QSignalBlocker block(resolutionPicker);
        const int index = resolutionPicker->findData(res);
        if (index >= 0)
            resolutionPicker->setCurrentIndex(index);
    }
    for (auto& node : project->nodes)
        node->markDirty();
    if (renderer)
        renderer->update();
}

void GraphWidget::applySeed(int seed)
{
    if (!project)
        return;
    project->randomSeed = seed;
    {
        QSignalBlocker block(seedInput);
        seedInput->setValue(seed);
    }
    for (auto& node : project->nodes)
        node->markDirty();
    if (renderer)
        renderer->update();
}

void GraphWidget::forgetScenes()
{
    scenes.clear();
}

void GraphWidget::forgetScene(const TextureProjectPtr& project)
{
    scenes.remove(project);
}

void GraphWidget::setTextureProject(TextureProjectPtr project)
{
    // Remember where the view was on the texture being left.
    if (this->project && scenes.contains(this->project)) {
        auto& cached = scenes[this->project];
        cached.transform = graph->transform();
        cached.center = graph->mapToScene(graph->viewport()->rect().center());
        cached.hasView = true;
    }

    // Update toolbar controls from project settings
    {
        QSignalBlocker b1(resolutionPicker);
        QSignalBlocker b2(seedInput);
        int resIndex = resolutionPicker->findData(project->textureWidth);
        resolutionPicker->setCurrentIndex(resIndex >= 0 ? resIndex : 5);
        resolutionPicker->setEnabled(true);
        seedInput->setValue(project->randomSeed);
        seedInput->setEnabled(true);
    }

    // Set library for search popup
    if (project && project->library) {
        searchPopup->setLibrary(project->library);
    }

    // Back to a texture shown before: its scene, as it was.
    if (scenes.contains(project)) {
        const CachedScene cached = scenes.value(project);
        this->scene = cached.scene;
        this->project = project;
        graph->setNodeGraphScene(scene);
        if (cached.hasView) {
            graph->setTransform(cached.transform);
            graph->centerOn(cached.center);
        }
        // Renders that finished while another texture was shown.
        for (const auto& node : project->nodes)
            if (auto gnode = scene->getNodeById(node->id); gnode && renderer)
                if (const GLuint texture = renderer->nodeTexture(node))
                    gnode->setTextureId(texture);
        scene->update();
        return;
    }

    auto scene = nodegraph::Scene::create();
    this->scene = scene;
    this->project = project;
    scenes.insert(project, {scene, QTransform(), QPointF(), false});

    // add nodes
    for (auto node : project->nodes) {
        this->addNode(node);
    }

    // add connections
    for (auto con : project->connections) {
        auto leftNode = scene->getNodeById(con->leftNode->id);
        auto rightNode = scene->getNodeById(con->rightNode->id);

        scene->connectNodes(leftNode, con->leftNodeOutputName, rightNode,
                            con->rightNodeInputName);
    }

    // add comments
    for (auto comment : project->comments) {
        auto gcomment = nodegraph::Comment::create();
        gcomment->setId(comment->id);
        gcomment->setText(comment->text);
        gcomment->setPos(comment->pos.x(), comment->pos.y());
        scene->addComment(gcomment);
    }

    // add frames
    for (auto frame : project->frames) {
        auto gframe = nodegraph::Frame::create();
        gframe->setId(frame->id);
        gframe->setTitle(frame->text);
        gframe->setColor(frame->color);
        gframe->setPos(frame->pos.x(), frame->pos.y());
        if (frame->size.x() > 0 && frame->size.y() > 0)
            gframe->setSize(frame->size.x(), frame->size.y());
        scene->addFrame(gframe);
    }

    // graph->setNodeGraphScene(nodegraph::ScenePtr(scene));
    graph->setNodeGraphScene(scene);

    // First time this texture is shown: start on its graph, not wherever the
    // view was left.
    if (!project->nodes.isEmpty())
        graph->centerOn(scene->itemsBoundingRect().center());
}

void GraphWidget::addNode(const TextureNodePtr& node)
{
    scene->addNode(createGraphNode(node));
}

void GraphWidget::syncPositionsToModel()
{
    if (!project || !scene)
        return;

    for (auto& node : project->nodes) {
        auto gnode = scene->getNodeById(node->id);
        if (gnode) {
            auto center = gnode->getCenter();
            node->pos = QVector2D(center.x(), center.y());
        }
    }

    for (auto& comment : project->comments) {
        auto gcomment = scene->getCommentById(comment->id);
        if (gcomment) {
            auto p = gcomment->pos();
            comment->pos = QVector2D(p.x(), p.y());
        }
    }

    for (auto& frame : project->frames) {
        auto gframe = scene->getFrameById(frame->id);
        if (gframe) {
            auto p = gframe->pos();
            frame->pos = QVector2D(p.x(), p.y());
            auto rect = gframe->frameRect();
            frame->size = QVector2D(rect.width(), rect.height());
        }
    }
}

void GraphWidget::dragEnterEvent(QDragEnterEvent* evt)
{
    // Only claim drags we actually handle (nodes/frames/comments dragged
    // from the Library panel). Anything else — e.g. a .texture file
    // dragged in from the OS — must be left ignored so Qt forwards it up
    // to MainWindow's dragEnterEvent instead of it being swallowed here.
    if (evt->mimeData()->hasFormat(LIBRARY_ITEM_MIME_FORMAT) ||
        evt->mimeData()->hasFormat(ProjectPanel::kAssetMime) ||
        evt->mimeData()->hasFormat(ProjectPanel::kShaderMime))
        evt->acceptProposedAction();
    else
        evt->ignore();
}

void GraphWidget::dragMoveEvent(QDragMoveEvent* evt)
{
    if (evt->mimeData()->hasFormat(LIBRARY_ITEM_MIME_FORMAT) ||
        evt->mimeData()->hasFormat(ProjectPanel::kAssetMime) ||
        evt->mimeData()->hasFormat(ProjectPanel::kShaderMime))
        evt->acceptProposedAction();
    else
        evt->ignore();
}

void GraphWidget::dropEvent(QDropEvent* evt)
{
    auto mimeData = evt->mimeData();

    // A shader texture from the Project panel: a node using it.
    if (mimeData->hasFormat(ProjectPanel::kShaderMime) && project && project->document) {
        const QString id = QString::fromUtf8(mimeData->data(ProjectPanel::kShaderMime));
        auto texture = project->document->textureById(id);
        if (texture) {
            addShaderNode(texture, false, graph->mapToScene(graph->viewport()->mapFrom(this, evt->position().toPoint())));
            evt->acceptProposedAction();
        }
        return;
    }

    // Images from the Project panel: an image node per image, using the
    // asset (spec §A8), as one undo step.
    if (mimeData->hasFormat(ProjectPanel::kAssetMime) && project && undoStack) {
        const QStringList ids =
            QString::fromUtf8(mimeData->data(ProjectPanel::kAssetMime)).split('\n');
        QPointF pos = this->graph->mapToScene(graph->viewport()->mapFrom(this, evt->position().toPoint()));
        undoStack->beginMacro(ids.size() == 1 ? "Add Image Node" : "Add Image Nodes");
        for (const QString& id : ids) {
            if (id.isEmpty())
                continue;
            auto* add = new AddNodeCommand(project, scene, renderer, "image",
                                           QVector2D(pos));
            const QString nodeId = add->nodeId();
            undoStack->push(add);
            auto node = project->nodes.value(nodeId);
            if (node && node->props.contains("image")) {
                const QString ref = AssetStore::refForId(id);
                const QVariant before = node->props["image"]->getValue();
                node->props["image"]->setValue(ref);
                project->markNodeAsDirty(node);
                undoStack->push(new PropertyChangeCommand(node, project, renderer,
                                                          "image", before, ref));
            }
            pos += QPointF(30, 30);
        }
        undoStack->endMacro();
        if (renderer)
            renderer->update();
        evt->acceptProposedAction();
        return;
    }
    if (mimeData->hasFormat(LIBRARY_ITEM_MIME_FORMAT)) {
        auto data = (const LibraryItemMimeData*)mimeData;
        auto scenePos = this->graph->mapToScene(graph->viewport()->mapFrom(this, evt->position().toPoint()));

        if (data->itemType == PopupItemType::Frame) {
            QString frameId =
                QUuid::createUuid().toString(QUuid::WithoutBraces);
            if (undoStack)
                undoStack->push(new AddFrameCommand(project, scene, frameId,
                                                    QVector2D(scenePos)));
            else {
                auto frame = nodegraph::Frame::create();
                frame->setPos(scenePos);
                scene->addFrame(frame);
                if (project) {
                    auto modelFrame = FramePtr(new Frame());
                    modelFrame->id = frame->id();
                    modelFrame->pos = QVector2D(scenePos);
                    project->frames[modelFrame->id] = modelFrame;
                }
            }
        }
        else if (data->itemType == PopupItemType::Comment) {
            QString commentId =
                QUuid::createUuid().toString(QUuid::WithoutBraces);
            if (undoStack)
                undoStack->push(new AddCommentCommand(project, scene, commentId,
                                                      QVector2D(scenePos)));
            else {
                auto comment = nodegraph::Comment::create();
                comment->setPos(scenePos);
                scene->addComment(comment);
                if (project) {
                    auto modelComment = CommentPtr(new Comment());
                    modelComment->id = comment->id();
                    modelComment->pos = QVector2D(scenePos);
                    project->comments[modelComment->id] = modelComment;
                }
            }
        }
        else {
            if (undoStack)
                undoStack->push(new AddNodeCommand(project, scene, renderer,
                                                   data->libraryItemName,
                                                   QVector2D(scenePos)));
            else {
                auto node = project->library->createNode(data->libraryItemName);
                node->pos = QVector2D(scenePos);
                project->addNode(node);
                addNode(node);
                renderer->update();
            }
        }

        evt->accept();
    }
    else {
        evt->ignore();
    }
}

bool GraphWidget::confirmResolutionChange(int from, int to)
{
    const int nodeCount = project ? project->nodes.size() : 0;
    const int64_t estimated =
        TextureRenderer::estimatedNodeTextureBytes(to) * nodeCount;
    const SystemInfo::GpuMemory mem =
        renderer ? renderer->queryGpuMemory() : SystemInfo::GpuMemory{};

    Telemetry::breadcrumb(
        "ui.resolution",
        std::to_string(from) + " -> " + std::to_string(to),
        {{"from", (int64_t)from},
         {"to", (int64_t)to},
         {"node_count", (int64_t)nodeCount},
         {"estimated_mb", estimated / (1024 * 1024)},
         {"vram_available_mb",
          mem.known ? mem.availableKb / 1024 : (int64_t)-1}});

    // Only worth asking when the driver actually reports free VRAM and we're
    // clearly over it. Where it doesn't (plenty of Mesa configurations), the
    // rollback in TextureRenderer covers us instead of nagging on a guess.
    const int64_t availableBytes = mem.availableKb * 1024;
    if (!mem.known || estimated <= availableBytes * 7 / 10)
        return true;

    const auto mb = [](int64_t bytes) {
        return QString::number(bytes / (1024 * 1024));
    };

    const auto choice = QMessageBox::warning(
        this, tr("Not enough video memory?"),
        tr("Rendering %1 nodes at %2 x %2 needs about %3 MB of video memory, "
           "but your GPU reports only %4 MB free.\n\n"
           "TextureLab will fall back to %5 x %5 if it runs out. Continue?")
            .arg(nodeCount)
            .arg(to)
            .arg(mb(estimated))
            .arg(mb(availableBytes))
            .arg(from),
        QMessageBox::Yes | QMessageBox::No, QMessageBox::No);

    if (choice != QMessageBox::Yes) {
        Telemetry::breadcrumb("ui.resolution", "resolution change declined by user",
                              {{"to", (int64_t)to}});
        return false;
    }

    return true;
}

void GraphWidget::onResolutionChangeFailed(int requested, int fallback,
                                           bool onLoad)
{
    {
        QSignalBlocker block(resolutionPicker);
        const int index = resolutionPicker->findData(fallback);
        if (index >= 0)
            resolutionPicker->setCurrentIndex(index);
    }

    if (onLoad) {
        QMessageBox::warning(
            this, tr("Not enough video memory"),
            tr("This texture is set to %1 x %1, but your GPU ran out of memory "
               "allocating it.\n\n"
               "It has been opened at %2 x %2 instead. Saving will store the "
               "lower resolution.")
                .arg(requested)
                .arg(fallback));
        return;
    }

    QMessageBox::warning(
        this, tr("Resolution change failed"),
        tr("Your GPU ran out of memory allocating textures at %1 x %1.\n\n"
           "The project has been returned to %2 x %2.")
            .arg(requested)
            .arg(fallback));
}

void GraphWidget::setTextureRenderer(TextureRenderer* renderer)
{
    this->renderer = renderer;

    // MainWindow clears the renderer with a null before building the next one
    // (setProject); connecting to it emits "invalid nullptr parameter" for
    // every signal below.
    if (!renderer)
        return;

    // Queued: rollBackResolution() emits this from inside TextureRenderer's
    // update loop, and onResolutionChangeFailed puts up a modal dialog. Letting
    // that spin an event loop mid-update would re-enter update() through the
    // renderer's queued nodeRendered callbacks.
    connect(renderer, &TextureRenderer::resolutionChangeFailed, this,
            &GraphWidget::onResolutionChangeFailed, Qt::QueuedConnection);

    connect(renderer, &TextureRenderer::thumbnailGenerated,
            [=](const QString& nodeId, GLint texId, const QPixmap& pixmap) {
                // scene->setNodeThumbnail(nodeId, pixmap);
                auto node = scene->getNodeById(nodeId);
                if (node) {
                    node->setTextureId(texId);
                    node->setThumbnail(pixmap);
                }
            });
}

void GraphWidget::keyPressEvent(QKeyEvent* event)
{
    if (event->key() == Qt::Key_Space) {
        // Show the search popup at the current mouse cursor position
        QPoint globalPos = QCursor::pos();
        QList<QPair<QString, QString>> shaders;
        if (project && project->document)
            for (const auto& t : project->document->textures)
                if (t->isShader())
                    shaders.append({t->textureId, t->name});
        searchPopup->setShaderTextures(shaders);
        // Graph textures this one can use: not itself, nor one using it.
        QList<QPair<QString, QString>> graphs;
        if (project && project->document)
            for (const auto& t : project->document->textures)
                if (!t->isShader() && project->document->instanceProblem(project, t).isEmpty())
                    graphs.append({t->textureId, t->name});
        searchPopup->setGraphTextures(graphs);
        searchPopup->show(globalPos);
        event->accept();
    }
    else {
        QMainWindow::keyPressEvent(event);
    }
}

void GraphWidget::executeCopy()
{
    if (!project || !scene)
        return;

    syncPositionsToModel();

    QList<QString> nodeIds, frameIds, commentIds;
    for (auto item : scene->selectedItems()) {
        if (item->type() == (int)nodegraph::SceneItemType::Node) {
            auto node = qgraphicsitem_cast<nodegraph::Node*>(item);
            if (node)
                nodeIds.append(node->id());
        }
        else if (item->type() == (int)nodegraph::SceneItemType::Frame) {
            auto frame = qgraphicsitem_cast<nodegraph::Frame*>(item);
            if (frame)
                frameIds.append(frame->id());
        }
        else if (item->type() == (int)nodegraph::SceneItemType::Comment) {
            auto comment = qgraphicsitem_cast<nodegraph::Comment*>(item);
            if (comment)
                commentIds.append(comment->id());
        }
    }

    if (nodeIds.isEmpty() && frameIds.isEmpty() && commentIds.isEmpty())
        return;

    Clipboard::copyItems(project, nodeIds, frameIds, commentIds);
}

void GraphWidget::executeCut()
{
    if (!project || !scene)
        return;

    executeCopy();

    QList<QString> nodeIds, frameIds, commentIds;
    for (auto item : scene->selectedItems()) {
        if (item->type() == (int)nodegraph::SceneItemType::Node) {
            auto node = qgraphicsitem_cast<nodegraph::Node*>(item);
            if (node)
                nodeIds.append(node->id());
        }
        else if (item->type() == (int)nodegraph::SceneItemType::Frame) {
            auto frame = qgraphicsitem_cast<nodegraph::Frame*>(item);
            if (frame)
                frameIds.append(frame->id());
        }
        else if (item->type() == (int)nodegraph::SceneItemType::Comment) {
            auto comment = qgraphicsitem_cast<nodegraph::Comment*>(item);
            if (comment)
                commentIds.append(comment->id());
        }
    }

    if (nodeIds.isEmpty() && frameIds.isEmpty() && commentIds.isEmpty())
        return;

    if (undoStack)
        undoStack->push(new DeleteItemsCommand(project, scene, renderer,
                                               nodeIds, frameIds, commentIds));
    else {
        for (const auto& id : nodeIds) {
            auto ngNode = scene->getNodeById(id);
            if (ngNode)
                scene->removeNode(ngNode);
            // also drops the node's connections and channel assignment,
            // marking downstream nodes dirty
            project->removeNode(id);
        }
        for (const auto& id : frameIds) {
            auto f = scene->getFrameById(id);
            if (f)
                scene->removeFrame(f);
            project->frames.remove(id);
        }
        for (const auto& id : commentIds) {
            auto c = scene->getCommentById(id);
            if (c)
                scene->removeComment(c);
            project->comments.remove(id);
        }
        if (renderer)
            renderer->update();
    }

    emit nodeSelectionChanged(TextureNodePtr(nullptr));
    emit frameSelectionChanged(FramePtr(nullptr));
    emit commentSelectionChanged(CommentPtr(nullptr));
}

void GraphWidget::executePaste()
{
    if (!project || !scene)
        return;

    QPointF viewCenter = graph->mapToScene(graph->viewport()->rect().center());

    if (undoStack) {
        auto* cmd = new PasteCommand(project, scene, renderer, viewCenter);
        if (cmd->isEmpty()) {
            delete cmd;
            return;
        }
        undoStack->push(cmd);
    }
    else {
        QList<TextureNodePtr> newNodes;
        QList<ConnectionPtr> newConnections;
        QList<CommentPtr> newComments;
        QList<FramePtr> newFrames;

        if (!Clipboard::pasteItems(project, viewCenter, newNodes,
                                   newConnections, newComments, newFrames))
            return;

        scene->clearSelection();
        for (auto& node : newNodes) {
            project->nodes[node->id] = node;
            addNode(node);
            auto ngNode = scene->getNodeById(node->id);
            if (ngNode)
                ngNode->setSelected(true);
        }
        for (auto& con : newConnections) {
            project->connections[con->id] = con;
            project->markNodeAsDirty(con->rightNode);
            auto l = scene->getNodeById(con->leftNode->id);
            auto r = scene->getNodeById(con->rightNode->id);
            if (l && r)
                scene->connectNodes(l, con->leftNodeOutputName, r, con->rightNodeInputName);
        }
        for (auto& comment : newComments) {
            project->comments[comment->id] = comment;
            auto gc = nodegraph::Comment::create();
            gc->setId(comment->id);
            gc->setText(comment->text);
            gc->setPos(comment->pos.x(), comment->pos.y());
            scene->addComment(gc);
            gc->setSelected(true);
        }
        for (auto& frame : newFrames) {
            project->frames[frame->id] = frame;
            auto gf = nodegraph::Frame::create();
            gf->setId(frame->id);
            gf->setTitle(frame->text);
            gf->setColor(frame->color);
            gf->setPos(frame->pos.x(), frame->pos.y());
            if (frame->size.x() > 0 && frame->size.y() > 0)
                gf->setSize(frame->size.x(), frame->size.y());
            scene->addFrame(gf);
            gf->setSelected(true);
        }
        if (renderer)
            renderer->update();
    }
}

void GraphWidget::setUndoStack(QUndoStack* stack) { undoStack = stack; }

void GraphWidget::addItemFromSearch(const QString& name, PopupItemType type,
                                    const QPoint& position)
{
    QPoint localPos = graph->mapFromGlobal(position);
    auto scenePos = graph->mapToScene(localPos);

    if (type == PopupItemType::NewShader) {
        addCustomShader(scenePos);
        return;
    }
    if (type == PopupItemType::Shader || type == PopupItemType::Texture) {
        if (project && project->document)
            if (auto shader = project->document->textureById(name))
                addShaderNode(shader, false, scenePos);
        return;
    }
    if (type == PopupItemType::Frame) {
        QString frameId = QUuid::createUuid().toString(QUuid::WithoutBraces);
        if (undoStack)
            undoStack->push(new AddFrameCommand(project, scene, frameId,
                                                QVector2D(scenePos)));
        else {
            auto frame = nodegraph::Frame::create();
            frame->setPos(scenePos);
            scene->addFrame(frame);
            if (project) {
                auto modelFrame = FramePtr(new Frame());
                modelFrame->id = frame->id();
                modelFrame->pos = QVector2D(scenePos);
                project->frames[modelFrame->id] = modelFrame;
            }
        }
    }
    else if (type == PopupItemType::Comment) {
        QString commentId = QUuid::createUuid().toString(QUuid::WithoutBraces);
        if (undoStack)
            undoStack->push(new AddCommentCommand(project, scene, commentId,
                                                  QVector2D(scenePos)));
        else {
            auto comment = nodegraph::Comment::create();
            comment->setPos(scenePos);
            scene->addComment(comment);
            if (project) {
                auto modelComment = CommentPtr(new Comment());
                modelComment->id = comment->id();
                modelComment->pos = QVector2D(scenePos);
                project->comments[modelComment->id] = modelComment;
            }
        }
    }
    else {
        if (!project || !project->library)
            return;

        if (undoStack)
            undoStack->push(new AddNodeCommand(project, scene, renderer, name,
                                               QVector2D(scenePos)));
        else {
            auto node = project->library->createNode(name);
            node->pos = QVector2D(scenePos);
            project->addNode(node);
            addNode(node);
            if (renderer)
                renderer->update();
        }
    }
}
void GraphWidget::syncShaderNodes(const QString& shaderId, bool error)
{
    for (auto it = scenes.begin(); it != scenes.end(); ++it) {
        const auto& texture = it.key();
        const auto& cached = it.value().scene;
        if (!cached)
            continue;
        for (const auto& node : texture->nodes) {
            if (!node->isTextureInstance() ||
                static_cast<TextureInstanceNode*>(node.data())->refTextureId != shaderId)
                continue;
            if (auto gnode = cached->getNodeById(node->id))
                syncGraphNode(gnode, node, nodeError(node, error));
        }
    }
}

bool GraphWidget::nodeError(const TextureNodePtr& node, bool shaderError) const
{
    if (!node || !node->isTextureInstance())
        return false;
    auto* instance = static_cast<TextureInstanceNode*>(node.data());
    if (!instance->isBound())
        return true;
    if (instance->refersToGraph())
        return renderer && !renderer->instanceError(node).isEmpty();
    return shaderError;
}

TextureProjectPtr GraphWidget::usedGraphOf(const TextureNodePtr& node) const
{
    if (!node || !node->isTextureInstance())
        return {};
    auto* instance = static_cast<TextureInstanceNode*>(node.data());
    auto used = instance->boundTexture.toStrongRef();
    return used && !used->isShader() ? used : TextureProjectPtr();
}

void GraphWidget::syncInstanceNode(const QString& nodeId)
{
    if (!project || !scene)
        return;
    auto node = project->getNodeById(nodeId);
    if (auto gnode = node ? scene->getNodeById(nodeId) : nodegraph::NodePtr())
        syncGraphNode(gnode, node,
                      nodeError(node, renderer && node->isTextureInstance() &&
                                          !renderer->shaderCompiledOk(
                                              static_cast<TextureInstanceNode*>(node.data())
                                                  ->refTextureId)));
}

void GraphWidget::setBreadcrumb(const QStringList& names)
{
    if (!breadcrumb)
        return;
    QStringList parts;
    for (int i = 0; i < names.size(); ++i) {
        const QString name = names[i].toHtmlEscaped();
        parts << (i + 1 < names.size()
                      ? QStringLiteral("<a href=\"%1\">%2</a>").arg(i).arg(name)
                      : QStringLiteral("<b>%1</b>").arg(name));
    }
    breadcrumb->setText(parts.join(QStringLiteral(" › ")));
    breadcrumbAction->setVisible(names.size() > 1);
}

// The keys an action triggers elsewhere, shown in a context menu (the menu
// entry itself doesn't own the shortcut).
static QAction* withKeys(QAction* action, const QKeySequence& keys)
{
    action->setShortcut(keys);
    action->setShortcutVisibleInContextMenu(true);
    return action;
}

static const char* kTextureNodesNeedV4 =
    "Shaders, textures as nodes and Input nodes are new in node library v4. "
    "Upgrade this texture (Library panel) to use them.";

bool GraphWidget::textureNodesAllowed(const QPointF* where) const
{
    const bool allowed = project && project->library && project->library->textureNodes;
    if (!allowed && where)
        QToolTip::showText(graph->mapToGlobal(graph->mapFromScene(*where)),
                           QString::fromLatin1(kTextureNodesNeedV4), graph);
    return allowed;
}

void GraphWidget::addExtractAction(QMenu& menu)
{
    auto* extract = menu.addAction("Create Texture from Selection", this,
                                   &GraphWidget::createTextureFromSelection);
    const bool can = project && project->document && undoStack && textureNodesAllowed() &&
                     !ExtractTextureCommand::extractable(project, selectedNodeIds()).isEmpty();
    extract->setEnabled(can);
    extract->setToolTip("Move the selected nodes into a new texture and use it here as "
                        "one node. Outputs and inputs stay.");
    if (project && !can && ExtractTextureCommand::routesOutside(project, selectedNodeIds()))
        extract->setToolTip("The selection feeds nodes outside it that feed back into it: "
                            "select those too, or the new node would feed itself.");
    if (project && !textureNodesAllowed())
        extract->setToolTip(QString::fromLatin1(kTextureNodesNeedV4));
}

QStringList GraphWidget::selectedNodeIds() const
{
    QStringList ids;
    if (!scene)
        return ids;
    for (auto* item : scene->selectedItems())
        if (item->type() == (int)nodegraph::SceneItemType::Node)
            if (auto* node = qgraphicsitem_cast<nodegraph::Node*>(item))
                ids << node->id();
    return ids;
}

void GraphWidget::createTextureFromSelection()
{
    // It leaves a texture node behind: library v4, like the menu item.
    if (!project || !project->document || !undoStack || !scene || !textureNodesAllowed())
        return;
    syncPositionsToModel();
    const QStringList ids = selectedNodeIds();
    if (ExtractTextureCommand::extractable(project, ids).isEmpty())
        return;

    ExtractTextureCommand::SceneHooks hooks;
    // This texture's scene, whichever is showing when undo runs.
    auto hostScene = scene;
    hooks.addNode = [hostScene](const TextureNodePtr& node) {
        hostScene->addNode(createGraphNode(node));
    };
    hooks.removeNode = [hostScene](const QString& nodeId) {
        if (auto gnode = hostScene->getNodeById(nodeId))
            hostScene->removeNode(gnode);
    };
    hooks.connect = [hostScene](const QString& leftId, const QString& leftOutput,
                                const QString& rightId, const QString& rightInput) {
        auto scene = hostScene;
        auto left = scene->getNodeById(leftId);
        auto right = scene->getNodeById(rightId);
        if (left && right)
            scene->connectNodes(left, leftOutput, right, rightInput);
    };
    const QString name = project->document->uniqueTextureName(project->name + " Part");
    auto* command = new ExtractTextureCommand(project->document, project, hooks, renderer,
                                              ids, name);
    if (!command->isValid()) {
        delete command;
        return;
    }
    const QString instanceId = command->instanceId();
    undoStack->push(command);
    syncInstanceNode(instanceId);
    selectNode(instanceId);
}

void GraphWidget::showNodeMenu(const nodegraph::NodePtr& gnode, const QPoint& globalPos)
{
    if (!project || !gnode)
        return;
    auto node = project->getNodeById(gnode->id());
    if (!node)
        return;
    const QString nodeId = node->id;
    // Actions run after the menu closes; look the node up again then.
    auto later = [this, nodeId](std::function<void(const TextureNodePtr&)> fn) {
        return [this, nodeId, fn]() {
            if (auto n = project ? project->getNodeById(nodeId) : TextureNodePtr())
                fn(n);
        };
    };

    QMenu menu(this);
    menu.setToolTipsVisible(true);

    // A graph texture used as a node.
    if (auto used = usedGraphOf(node)) {
        menu.addAction("Open Texture", this, later([this](const TextureNodePtr& n) {
                           if (auto t = usedGraphOf(n))
                               emit openTextureRequested(t, n->id);
                       }));
    }
    // Shader
    else if (node->isTextureInstance()) {
        const bool bound = static_cast<TextureInstanceNode*>(node.data())->isBound();
        menu.addAction("Edit Code", this,
                       later([this](const TextureNodePtr& n) { emit editShaderRequested(n); }))
            ->setEnabled(bound);
        auto* dup = menu.addAction("Duplicate as New Shader", this,
                                   [this, nodeId]() { duplicateAsNewShader(nodeId); });
        dup->setEnabled(bound);
        dup->setToolTip("Copy the shader into a new shader texture and use the "
                        "copy in this node only.");
    }
    else {
        const QString reason = shaderconvert::unsupportedReason(node);
        auto* convert = menu.addAction("Convert to Custom Shader", this,
                                       [this, nodeId]() { convertToCustomShader(nodeId); });
        convert->setEnabled(reason.isEmpty() && project->document && textureNodesAllowed());
        convert->setToolTip(!reason.isEmpty()          ? reason
                            : !textureNodesAllowed()   ? QString::fromLatin1(kTextureNodesNeedV4)
                                                       : QStringLiteral("Make a shader texture from this node's "
                                                                        "code and use it here instead."));
    }
    if (node->isTextureInstance()) {
        auto* clean = menu.addAction("Clean Up", this, [this, nodeId]() { cleanUpInstance(nodeId); });
        clean->setEnabled(static_cast<TextureInstanceNode*>(node.data())->hasDrift());
        clean->setToolTip("Remove the connections and values kept for ports and "
                          "parameters the texture no longer has.");
    }
    menu.addSeparator();

    // Output
    menu.addAction("Show in 2D View", this,
                   later([this](const TextureNodePtr& n) { emit nodeDoubleClicked(n); }));
    auto* channels = menu.addMenu("Texture Channel");
    TextureChannel current = TextureChannel::None;
    for (auto it = project->textureChannels.cbegin(); it != project->textureChannels.cend(); ++it)
        if (it.value().node == nodeId)
            current = it.key();
    const QList<QPair<TextureChannel, QString>> channelNames = {
        {TextureChannel::None, "None"},           {TextureChannel::Albedo, "Albedo"},
        {TextureChannel::Normal, "Normal"},       {TextureChannel::Metalness, "Metalness"},
        {TextureChannel::Roughness, "Roughness"}, {TextureChannel::Height, "Height"},
        {TextureChannel::Alpha, "Alpha"},         {TextureChannel::AO, "AO"}};
    auto* channelGroup = new QActionGroup(channels);
    for (const auto& [channel, label] : channelNames) {
        if (channel == TextureChannel::Albedo)
            channels->addSeparator();
        auto* a = channels->addAction(label, this,
                                      later([this, channel](const TextureNodePtr& n) {
                                          emit textureChannelRequested(channel, n);
                                      }));
        a->setCheckable(true);
        a->setChecked(channel == current);
        channelGroup->addAction(a);
    }
    menu.addAction("Save Image...", this,
                   later([this](const TextureNodePtr& n) { emit saveImageRequested(n); }));
    menu.addAction("Copy Image", this,
                   later([this](const TextureNodePtr& n) { emit copyImageRequested(n); }));
    menu.addSeparator();

    // Edit
    withKeys(menu.addAction("Cut", this, &GraphWidget::executeCut), QKeySequence::Cut);
    withKeys(menu.addAction("Copy", this, &GraphWidget::executeCopy), QKeySequence::Copy);
    withKeys(menu.addAction("Paste", this, &GraphWidget::executePaste), QKeySequence::Paste);
    menu.addSeparator();
    addExtractAction(menu);
    withKeys(menu.addAction("Delete", this, [this]() { graph->deleteSelection(); }),
             QKeySequence::Delete);

    menu.exec(globalPos);
}

void GraphWidget::showBackgroundMenu(const QPoint& globalPos)
{
    if (!project)
        return;
    QMenu menu(this);
    menu.setToolTipsVisible(true);
    withKeys(menu.addAction("Add Node...", this,
                            [this, globalPos]() {
                                QList<QPair<QString, QString>> shaders;
                                if (project && project->document)
                                    for (const auto& t : project->document->textures)
                                        if (t->isShader())
                                            shaders.append({t->textureId, t->name});
                                searchPopup->setShaderTextures(shaders);
                                searchPopup->show(globalPos);
                            }),
             QKeySequence(Qt::Key_Space));
    auto* shaders = menu.addMenu(themedToolIcon(":/icons/code.svg"), "Add Custom Shader");
    shaders->setEnabled(project->document && textureNodesAllowed());
    if (!textureNodesAllowed())
        shaders->menuAction()->setToolTip(QString::fromLatin1(kTextureNodesNeedV4));
    shaders->setToolTipsVisible(true);
    const QPointF scenePos = graph->mapToScene(graph->mapFromGlobal(globalPos));
    for (const auto& t : shadersource::templates()) {
        const QString id = t.id;
        shaders->addAction(t.name, this, [this, scenePos, id]() { addCustomShader(scenePos, id); })
            ->setToolTip(t.description);
    }
    // A port of the texture's interface (spec §A5), for when it's used as
    // a node in another texture.
    auto* addInput = menu.addAction("Add Input", this, [this, scenePos]() {
        if (!project || !textureNodesAllowed(&scenePos))
            return;
        if (undoStack)
            undoStack->push(new AddNodeCommand(project, scene, renderer,
                                               QLatin1String(GraphInputNode::kTypeName),
                                               QVector2D(scenePos)));
        else if (auto node = project->library->createNode(GraphInputNode::kTypeName)) {
            node->pos = QVector2D(scenePos);
            project->addNode(node);
            addNode(node);
            if (renderer)
                renderer->update();
        }
    });
    addInput->setEnabled(textureNodesAllowed());
    if (!textureNodesAllowed())
        addInput->setToolTip(QString::fromLatin1(kTextureNodesNeedV4));
    menu.addAction("Add Frame", this, [this, globalPos]() {
        addItemFromSearch({}, PopupItemType::Frame, globalPos);
    });
    menu.addAction("Add Comment", this, [this, globalPos]() {
        addItemFromSearch({}, PopupItemType::Comment, globalPos);
    });
    menu.addSeparator();
    withKeys(menu.addAction("Paste", this, &GraphWidget::executePaste), QKeySequence::Paste);
    if (scene && !scene->selectedItems().isEmpty()) {
        menu.addSeparator();
        addExtractAction(menu);
        withKeys(menu.addAction("Delete", this, [this]() { graph->deleteSelection(); }),
                 QKeySequence::Delete);
    }
    menu.exec(globalPos);
}

void GraphWidget::convertToCustomShader(const QString& nodeId)
{
    if (!project || !project->document || !project->library || !undoStack)
        return;
    auto node = project->getNodeById(nodeId);
    if (!node || !shaderconvert::unsupportedReason(node).isEmpty() || !textureNodesAllowed())
        return;
    auto conversion =
        shaderconvert::fromNode(node, project->library->createNode(node->typeName));
    auto shader = Project::createShaderTexture(conversion.definition.toJson(),
                                               conversion.code);
    shader->name = project->document->uniqueTextureName(
        node->title.isEmpty() ? node->typeName : node->title);
    shader->filePath = project->filePath;
    undoStack->push(new ConvertShaderCommand(project->document, project, scene, renderer,
                                             nodeId, shader, std::move(conversion)));
    selectNode(nodeId);
    emit shaderNodeAdded(shader, nodeId, true);
}

void GraphWidget::duplicateAsNewShader(const QString& nodeId)
{
    if (!project || !project->document || !undoStack)
        return;
    auto node = project->getNodeById(nodeId);
    if (!node || !node->isTextureInstance())
        return;
    auto source = static_cast<TextureInstanceNode*>(node.data())->boundTexture.toStrongRef();
    if (!source || !source->shader)
        return;
    auto copy = Project::createShaderTexture(source->shader->definition.toJson(),
                                             source->shader->code);
    copy->name = project->document->uniqueTextureName(source->name + " copy");
    copy->filePath = project->filePath;
    auto texture = project;
    auto changed = [this, texture, nodeId]() {
        auto cached = scenes.value(texture).scene;
        auto n = texture->getNodeById(nodeId);
        if (cached && n)
            if (auto gnode = cached->getNodeById(nodeId))
                syncGraphNode(gnode, n, false);
    };
    undoStack->push(new RetargetShaderCommand(project->document, project, renderer,
                                              nodeId, copy, changed));
    selectNode(nodeId);
    emit shaderNodeAdded(copy, nodeId, true);
}

void GraphWidget::cleanUpInstance(const QString& nodeId)
{
    if (!project || !undoStack)
        return;
    auto texture = project;
    auto sync = [this, texture, nodeId]() {
        auto cached = scenes.value(texture).scene;
        auto n = texture->getNodeById(nodeId);
        if (cached && n)
            if (auto gnode = cached->getNodeById(nodeId))
                syncGraphNode(gnode, n, nodeError(n, false));
        emit instanceCleanedUp(nodeId);
    };
    undoStack->push(new CleanUpInstanceCommand(project->document, project, scene, renderer,
                                               nodeId, sync));
}

void GraphWidget::centerOnNode(const QString& nodeId)
{
    if (!scene)
        return;
    if (auto gnode = scene->getNodeById(nodeId))
        graph->centerOn(gnode.data());
}

QPointF GraphWidget::viewCenter() const
{
    return graph->mapToScene(graph->viewport()->rect().center());
}

void GraphWidget::addShaderNode(const TextureProjectPtr& shader, bool isNew,
                                const QPointF& scenePos)
{
    if (!project || !project->document || !shader || !undoStack)
        return;
    if (!textureNodesAllowed(&scenePos))
        return;
    // A graph texture that would use itself, or nest too deep (spec §A6.3).
    const QString problem = project->document->instanceProblem(project, shader);
    if (!problem.isEmpty()) {
        QToolTip::showText(graph->mapToGlobal(graph->mapFromScene(scenePos)), problem, graph);
        return;
    }
    auto* add = new AddNodeCommand(project, scene, renderer,
                                   QLatin1String(TextureInstanceNode::kTypeName),
                                   QVector2D(scenePos));
    add->useShader(project->document, shader, isNew);
    const QString nodeId = add->nodeId();
    undoStack->push(add);
    selectNode(nodeId);
    emit shaderNodeAdded(shader, nodeId, isNew);
}

void GraphWidget::addCustomShader(const QPointF& scenePos, const QString& templateId)
{
    if (!project || !project->document)
        return;
    const auto t = shadersource::shaderTemplate(templateId);
    auto shader = Project::createShaderTexture(t.definition.toJson(), t.code);
    shader->name = project->document->uniqueTextureName("Custom Shader");
    shader->filePath = project->filePath;
    addShaderNode(shader, true, scenePos);
}

void GraphWidget::selectNode(const QString& nodeId)
{
    if (!scene)
        return;
    auto gnode = scene->getNodeById(nodeId);
    if (!gnode)
        return;
    scene->clearSelection();
    gnode->setSelected(true);
    graph->centerOn(gnode.data());
}
