#include "mainwindow.h"
#include "textureinstancenode.h"
#include "widgets/shader/shadereditorwidget.h"

#include <utility>
#include <vector>

#include <QCoreApplication>
#include <QDebug>
#include <QFile>
#include <QFileDialog>
#include <QFileInfo>
#include <QHBoxLayout>
#include <QIcon>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLabel>
#include <QPainter>
#include <QPixmap>
#include <QShortcut>
#include <QLayout>
#include <QList>
#include <QMenu>
#include <QMenuBar>
#include <QMessageBox>
#include <QRegularExpression>
#include <QMimeData>
#include <QOpenGLContext>
#include <QOpenGLFunctions>
#include <QProgressBar>
#include <QPushButton>
#include <QEventLoop>
#include <QProgressDialog>
#include <QApplication>
#include <QBuffer>
#include <QSaveFile>
#include <QSet>
#include <QSettings>
#include <QStatusBar>
#include <QTimer>
#include <QToolBar>
#include <QToolButton>

#include "DockAreaWidget.h"
#include "DockSplitter.h"
#include "layouts/layoutmanager.h"

#include "catalogservice.h"
#include "exporter.h"
#include "exportnames.h"
#include "launcher/launcherwindow.h"
#include "telemetry.h"
#include "thememanager.h"
#include "widgets/themedicon.h"
#include "widgets/variables/variableswidget.h"
#include "tokens.h"
#include "undo/undocommands.h"
#include "widgets/aboutdialog.h"
#include "widgets/exportdialog.h"
#include "widgets/graphwidget.h"
#include "widgets/projectpanel.h"
#include "widgets/scenepanel.h"
#include "widgets/renderpanel.h"
#include "undo/documentcommands.h"
#include "widgets/librarywidget.h"
#include "widgets/properties/propertieswidget.h"
#include "widgets/view2dwidget.h"
#include "widgets/view3dwidget.h"

#include "viewer3d.h"

#include "libraries/libraryversionmigrator.h"
#include "libraries/libversion.h"
#include "models.h"
#include "project.h"
#include "package/assetstore.h"
#include "package/tlab.h"
#include "props.h"

#include "graph/scene.h"
#include "graphics/texturerenderer.h"

MainWindow::MainWindow(QWidget* parent) : QMainWindow(parent)
{
    resize(1280, 720);
    setAcceptDrops(true);
    qApp->installEventFilter(this); // for QEvent::Quit, see eventFilter()

    // One stack per texture for graph edits, plus one for the document
    // (spec §A7.5). The group's active stack is what Undo/Redo act on: the
    // document's while the Project panel has focus, the active texture's
    // otherwise.
    undoGroup = new QUndoGroup(this);
    documentStack = new QUndoStack(this);
    undoGroup->addStack(documentStack);
    connect(documentStack, &QUndoStack::cleanChanged, this,
            &MainWindow::onCleanChanged);

    // Any command (or its undo) can add, remove or re-point the node a
    // texture channel maps to — deleting an assigned node being the obvious
    // one. Re-sync the viewer and the graph's channel labels from the model
    // after every stack move so they can't drift, and kick the render loop in
    // case the command marked nodes dirty without rendering them.
    connect(undoGroup, &QUndoGroup::indexChanged, this, [this](int) {
        if (!this->project)
            return;

        // Undoing a delete, or a Convert to Custom Shader, puts back a new
        // node object under the same id: keep the 2D view on it.
        if (auto shown = this->view2DWidget->selectedNode()) {
            auto current = this->project->nodes.value(shown->id);
            if (current && current != shown)
                this->view2DWidget->setSelectedNode(current);
        }

        // An edit to a graph texture other graphs use: their nodes follow its
        // interface (spec §A6.1).
        if (document)
            document->graphEdited(this->project);

        // undo/redo changes prop values behind the properties panel's back
        this->propWidget->syncPropBaselines();
        // graph edits (deleting or pasting linked nodes) change variable links
        this->variablesWidget->refreshIfChanged();

        // this fires on every push too (including merged ones, i.e. every
        // step of a slider scrub), so only touch the viewer when the channel
        // mapping actually changed
        if (this->syncedChannels != this->project->textureChannels) {
            this->syncedChannels = this->project->textureChannels;
            this->passTextureChannelsToViewer3D();
            this->syncChannelLabelsToScene();
            this->view3DWidget->reRender();
        }

        if (this->renderer)
            this->renderer->update();

        // Graph edits change which images are used. Collecting that walks
        // every texture, so not on every step of a slider drag.
        projectPanelRefresh->start();
    });
    projectPanelRefresh = new QTimer(this);
    projectPanelRefresh->setSingleShot(true);
    projectPanelRefresh->setInterval(300);
    connect(projectPanelRefresh, &QTimer::timeout, this, [this]() {
        if (projectPanel)
            projectPanel->refresh();
    });

    // Undo follows focus: the Project panel edits the document, everything
    // else the active texture.
    connect(qApp, &QApplication::focusChanged, this, [this](QWidget*, QWidget* now) {
        if (!now || !projectPanel || !undoStack)
            return;
        // The texture's history in the panels that edit it; everywhere else
        // in the window (Project and Scene panels, the 3D view, Properties
        // showing a scene item) the document's.
        if (!this->isAncestorOf(now))
            return;
        const bool textureEdit =
            graphWidget->isAncestorOf(now) || graphWidget == now ||
            view2DWidget->isAncestorOf(now) || variablesWidget->isAncestorOf(now) ||
            libraryWidget->isAncestorOf(now) ||
            (propWidget->isAncestorOf(now) && !propWidget->isShowingScene());
        undoGroup->setActiveStack(textureEdit ? undoStack : documentStack);
    });

    this->setupToolbar();

    this->renderer = nullptr;
    this->exportDialog = nullptr;

    statusLabel = new QLabel("Ready");
    progressBar = new QProgressBar();
    progressBar->setRange(0, 1);
    progressBar->setValue(1);
    progressBar->setFixedWidth(180);
    progressBar->setTextVisible(false);

    auto* statusWidget = new QWidget();
    auto* statusLayout = new QHBoxLayout(statusWidget);
    // statusLayout->setContentsMargins(4, 0, 4, 0);
    statusLayout->setContentsMargins(0, 0, 0, 0);
    statusLayout->setSpacing(6);
    statusLayout->addStretch();
    // Version + build hash on the left so it's legible in screenshots
    // (matches the build artifact name, e.g.
    // texturelab-win-v0.4.0-beta-<hash>).
    auto* versionLabel = new QLabel(QCoreApplication::applicationVersion());
    versionLabel->setObjectName(
        "StatusVersionLabel"); // styled in resources/qss/app.qss.in
    versionLabel->setToolTip("Application version and build hash");
    statusBar()->addWidget(versionLabel);

    // Home: reopens the launcher over the editor (LAUNCHER_PRD.md §7).
    auto* homeButton = new QToolButton();
    homeButton->setObjectName("StatusHomeButton");
    homeButton->setText("⌂");
    homeButton->setToolTip("Show all textures");
    homeButton->setCursor(Qt::PointingHandCursor);
    connect(homeButton, &QToolButton::clicked, this, &MainWindow::showLauncher);
    statusBar()->addWidget(homeButton);

    statusLayout->addWidget(statusLabel, 0, Qt::AlignVCenter);
    statusLayout->addWidget(progressBar, 0, Qt::AlignVCenter);
    statusBar()->addWidget(statusWidget, 1);

    this->dockManager = new ads::CDockManager(this);

    // Theme the dock system. ADS installs its own default stylesheet on the
    // dock manager (constructor -> loadStylesheet), which overrides the global
    // app sheet for ads--* widgets. We keep that default (it carries button
    // icons and layout metrics) and append our token-driven color overrides.
    // Rebuilt on every theme change so it also picks up --dev-theme
    // hot-reloads.
    this->adsDefaultStyleSheet = this->dockManager->styleSheet();
    auto applyDockTheme = [this]() {
        ThemeManager& tm = ThemeManager::instance();
        // Qt prefers an ancestor widget's stylesheet over qApp, so app.qss
        // rules (e.g. #AccordionHeader) don't reach widgets inside docks unless
        // we also hand them to the dock manager. Order: ADS default -> ADS
        // overrides -> app rules (last so our tokens win over ADS's
        // palette()-based defaults).
        // The call below applies the composed theme sheet (ADS default + ADS
        // overrides + app rules) to the dock manager — it IS the theming, not an
        // inline widget style; the short marker keeps the hygiene gate happy even
        // if a formatter wraps the line.
        const QString sheet = this->adsDefaultStyleSheet + "\n" +
                              tm.adsStyleSheet() + "\n" + tm.appStyleSheet();
        this->dockManager->setStyleSheet(sheet); // theme-exempt
    };
    applyDockTheme();
    connect(&ThemeManager::instance(), &ThemeManager::themeChanged, this,
            applyDockTheme);

    // Thicker gutters between panels. ADS/QSplitter ignore QSS handle width, so
    // set handleWidth in code — on the initial layout and whenever a new dock
    // area (hence a new splitter) is created (drag-docking).
    auto applySplitterWidth = [this]() {
        for (auto* s : this->dockManager->findChildren<ads::CDockSplitter*>())
            s->setHandleWidth(1);
    };
    connect(
        this->dockManager, &ads::CDockManager::dockAreaCreated, this,
        [applySplitterWidth](ads::CDockAreaWidget*) { applySplitterWidth(); });

    this->setupDocks();
    applySplitterWidth();

    // Editing layouts (spec §B4.2, §C5): Graph is the arrangement above;
    // Shader and Presentation rearrange the same docks.
    layouts = new LayoutManager(dockManager, this);
    layouts->addLayout("graph", "Graph");
    layouts->addLayout("shader", "Shader", 2, [this]() { arrangeShaderLayout(); });
    layouts->addLayout("presentation", "Presentation", 3,
                       [this]() { arrangePresentationLayout(); });
    connect(layouts, &LayoutManager::layoutChanged, this, [this](const QString& id) {
        // The user presenting, not the saved layout coming back at startup.
        if (id == QLatin1String("presentation") && scenePanel && layoutsRestored)
            scenePanel->ensurePresentationScene();
    });
    toolBar->insertWidget(exportButtonAction, layouts->createSwitcher(toolBar));

    // After the docks: the Edit menu reuses the graph's clipboard actions.
    this->setupMenus();

    // setup callbacks for the widgets that are created once
    connect(this->graphWidget, &GraphWidget::nodeSelectionChanged,
            [this](const TextureNodePtr& node) {
                if (!!node) {
                    this->propWidget->setSelectedNode(node);
                    // A shader node: the shader panels show its shader.
                    if (node->isTextureInstance())
                        if (auto shader = static_cast<TextureInstanceNode*>(node.data())
                                              ->boundTexture.toStrongRef();
                            shader && shader->isShader())
                            openShader(shader, node->id, false);
                }
                else {
                    this->propWidget->clearSelection();
                    // this->view2DWidget->clearSelection();
                }
            });

    connect(this->graphWidget, &GraphWidget::nodeDoubleClicked,
            [this](const TextureNodePtr& node) {
                if (!!node) {
                    this->view2DWidget->setSelectedNode(node);
                }
                else {
                    this->view2DWidget->clearSelection();
                }
            });

    // Shader nodes (spec §B5).
    auto editShaderOf = [this](const TextureNodePtr& node) {
        if (!node || !node->isTextureInstance())
            return;
        auto shader =
            static_cast<TextureInstanceNode*>(node.data())->boundTexture.toStrongRef();
        if (!shader || !shader->isShader())
            return;
        view2DWidget->setSelectedNode(node);
        openShader(shader, node->id, true);
    };

    // Graph textures used as nodes (spec §A8): opening one goes into it,
    // and the breadcrumb leads back.
    connect(graphWidget, &GraphWidget::openTextureRequested, this,
            [this](const TextureProjectPtr& texture, const QString& nodeId) {
                openThrough(texture, nodeId);
            });
    connect(propWidget, &PropertiesWidget::openTextureRequested, this,
            [this](const TextureNodePtr& node) {
                if (!node || !node->isTextureInstance())
                    return;
                auto used = static_cast<TextureInstanceNode*>(node.data())
                                ->boundTexture.toStrongRef();
                if (used && !used->isShader())
                    openThrough(used, node->id);
            });
    connect(graphWidget, &GraphWidget::breadcrumbClicked, this, [this](int index) {
        if (index < 0 || index >= navTrail.size())
            return;
        const auto target = navTrail[index].texture.toStrongRef();
        const QString through = index + 1 < navTrail.size() ? navTrail[index + 1].nodeId : QString();
        if (!target)
            return;
        navTrail.resize(index + 1);
        navigating = true;
        setActiveTexture(target);
        navigating = false;
        updateBreadcrumb();
        // Back on the node it was opened through.
        if (!through.isEmpty())
            graphWidget->selectNode(through);
    });
    connect(propWidget, &PropertiesWidget::cleanUpRequested, this,
            [this](const TextureNodePtr& node) {
                if (node)
                    graphWidget->cleanUpInstance(node->id);
            });
    connect(graphWidget, &GraphWidget::instanceCleanedUp, this,
            [this](const QString&) { propWidget->refreshFromModel(); });
    propWidget->instanceErrorFor = [this](const TextureNodePtr& node) {
        return renderer ? renderer->instanceError(node) : QString();
    };
    connect(propWidget, &PropertiesWidget::editShaderRequested, this, editShaderOf);
    connect(graphWidget, &GraphWidget::editShaderRequested, this, editShaderOf);
    connect(graphWidget, &GraphWidget::shaderNodeAdded, this,
            [this, editShaderOf](const TextureProjectPtr& shader, const QString& nodeId,
                                 bool isNew) {
                auto node = project ? project->nodes.value(nodeId) : TextureNodePtr();
                if (isNew)
                    editShaderOf(node);
                else
                    openShader(shader, nodeId, false);
            });
    connect(shaderEditor, &ShaderEditorWidget::probeRequested, this,
            [this](const TextureProjectPtr& graph, const QString& nodeId,
                   const QString& itemId) {
                if (graph != project)
                    return;
                auto node = graph->nodes.value(nodeId);
                if (!node)
                    return;
                // An input: whatever is wired into it. Anything else: the
                // node's own output.
                TextureNodePtr shown = node;
                for (const auto& con : std::as_const(graph->connections))
                    if (con->rightNode == node && con->rightNodeInputName == itemId)
                        shown = con->leftNode;
                view2DWidget->setSelectedNode(shown);
            });
    connect(shaderEditor, &ShaderEditorWidget::backToGraphRequested, this,
            [this]() { layouts->switchTo("graph"); });
    connect(shaderEditor, &ShaderEditorWidget::addToGraphRequested, this,
            [this](const TextureProjectPtr& shader) {
                graphWidget->addShaderNode(shader, false, graphWidget->viewCenter());
            });

    connect(this->graphWidget, &GraphWidget::frameSelectionChanged,
            [this](const FramePtr& frame) {
                if (!!frame) {
                    this->propWidget->setSelectedFrame(frame);
                }
                else {
                    this->propWidget->clearSelection();
                }
            });

    connect(this->graphWidget, &GraphWidget::commentSelectionChanged,
            [this](const CommentPtr& comment) {
                if (!!comment) {
                    this->propWidget->setSelectedComment(comment);
                }
                else {
                    this->propWidget->clearSelection();
                }
            });

    connect(this->propWidget, &PropertiesWidget::framePropertyChanged,
            [this](const FramePtr& frame) {
                this->graphWidget->syncFrameToScene(frame);
            });

    connect(this->propWidget, &PropertiesWidget::commentPropertyChanged,
            [this](const CommentPtr& comment) {
                this->graphWidget->syncCommentToScene(comment);
            });

    // Texture variables. A variable change rewrites linked props, so it
    // re-renders like a prop edit; structural changes refresh the panels.
    connect(this->propWidget, &PropertiesWidget::variablesChanged, this,
            [this]() { this->variablesWidget->refresh(); });
    connect(this->propWidget, &PropertiesWidget::variableActivated, this,
            [this](const QString& id) {
                this->variablesWidget->selectVariable(id);
                this->variablesDock->setAsCurrentTab();
            });
    connect(this->variablesWidget, &VariablesWidget::valueChanged, this,
            [this]() {
                if (this->renderer && !!this->project)
                    this->renderer->update();
                this->view2DWidget->reRenderNode();
                this->view3DWidget->reRender();
            });
    connect(this->variablesWidget, &VariablesWidget::variablesChanged, this,
            [this]() { this->propWidget->refreshFromModel(); });
    connect(this->variablesWidget, &VariablesWidget::nodeActivated, this,
            [this](const QString& nodeId) {
                this->graphWidget->selectNode(nodeId);
                this->propertiesDock->setAsCurrentTab();
            });

    connect(this->propWidget, &PropertiesWidget::propertyUpdated,
            [this](const QString& name, const QVariant& value) {
                if (this->renderer && !!this->project) {
                    this->renderer->update();
                }

                this->view2DWidget->reRenderNode();
                this->view3DWidget->reRender();
            });

    // From the Properties panel or a node's context menu.
    auto assignTextureChannel =
        [this](const TextureChannel& name, const TextureNodePtr& node, const QString& port) {
            if (!this->project || !node)
                return;
            const ChannelRef ref(node->id, port.isEmpty() ? node->outputs.value(0, "output") : port);

            auto syncViewer = [this]() {
                this->passTextureChannelsToViewer3D();
                this->syncChannelLabelsToScene();
                this->view3DWidget->reRender();
                if (this->renderer)
                    this->renderer->update();
            };

            if (name == TextureChannel::None) {
                // Unassign this node from whichever channel it's in
                for (auto ch : this->project->textureChannels.keys()) {
                    if (this->project->textureChannels[ch] == ref) {
                        // Apply immediately, then push command (first-redo
                        // no-op)
                        this->project->textureChannels.remove(ch);
                        syncViewer();
                        if (undoStack)
                            undoStack->push(new TextureChannelAssignCommand(
                                this->project, ch, ref, ChannelRef(), syncViewer));
                        break;
                    }
                }
            }
            else {
                const ChannelRef old = this->project->textureChannels.value(name);
                // Apply immediately, then push command (first-redo no-op)
                this->project->textureChannels[name] = ref;
                syncViewer();
                if (undoStack)
                    undoStack->push(new TextureChannelAssignCommand(
                        this->project, name, old, ref, syncViewer));
            }
            // The Properties panel shows the channel.
            if (this->propWidget)
                this->propWidget->refreshFromModel();
        };
    connect(this->propWidget, &PropertiesWidget::textureChannelUpdated, this,
            assignTextureChannel);
    connect(this->graphWidget, &GraphWidget::textureChannelRequested, this,
            [assignTextureChannel](TextureChannel channel, const TextureNodePtr& node) {
                // The node's first output; the Properties panel picks others.
                assignTextureChannel(channel, node, QString());
            });
    connect(this->graphWidget, &GraphWidget::saveImageRequested, this,
            [this](const TextureNodePtr& node) {
                this->view2DWidget->setSelectedNode(node);
                this->view2DWidget->saveTextureAsImage();
            });
    connect(this->graphWidget, &GraphWidget::copyImageRequested, this,
            [this](const TextureNodePtr& node) {
                this->view2DWidget->setSelectedNode(node);
                this->view2DWidget->copyTextureToClipboard();
            });

    // set default empty project
    auto project = TextureProject::createEmpty();
    this->setProject(project);

    // GPU details go to Sentry from TextureRenderer::setup(), where a
    // context is guaranteed current (see SystemInfo::reportGpuContext()).
}

TextureProjectPtr MainWindow::sceneTexture() const
{
    if (document && document->activeScene && !document->activeScene->objects.isEmpty())
        return objectTexture(document->activeScene->objects.first());
    return project;
}

TextureProjectPtr MainWindow::objectTexture(const SceneObject& object) const
{
    if (document && !object.texture.isEmpty())
        if (auto t = document->textureById(object.texture))
            if (!t->isShader())
                return t;
    return project;
}

namespace {
TextureChannel channelForSlot(const QString& slot)
{
    static const QHash<QString, TextureChannel> map = {
        {"albedo", TextureChannel::Albedo},       {"normal", TextureChannel::Normal},
        {"metalness", TextureChannel::Metalness}, {"roughness", TextureChannel::Roughness},
        {"height", TextureChannel::Height},       {"ao", TextureChannel::AO},
        {"alpha", TextureChannel::Alpha}};
    return map.value(slot, TextureChannel::None);
}
} // namespace

ViewMaps MainWindow::mapsFor(const SceneObject& object) const
{
    ViewMaps maps;
    const auto texture = objectTexture(object);
    if (!texture || !renderer)
        return maps;
    GLuint* targets[] = {&maps.albedo, &maps.normal, &maps.metalness, &maps.roughness,
                       &maps.height, &maps.ao,     &maps.alpha};
    const QStringList& names = SceneObject::materialSlots();
    for (int i = 0; i < names.size(); ++i) {
        const TextureChannel channel = channelForSlot(object.channelFor(names[i]));
        if (channel == TextureChannel::None || !texture->textureChannels.contains(channel))
            continue;
        const ChannelRef ref = texture->textureChannels.value(channel);
        // Nodes the renderer has no texture for yet show nothing; they're
        // picked up when their render arrives.
        if (auto node = texture->getNodeById(ref.node))
            *targets[i] = renderer->nodeTexture(node, ref.port);
    }
    return maps;
}

bool MainWindow::feedsSceneObject(const TextureProjectPtr& texture, const QString& nodeId,
                                  bool* height) const
{
    if (height)
        *height = false;
    if (!document || !document->activeScene || !texture)
        return false;
    bool feeds = false;
    for (const auto& object : document->activeScene->objects) {
        if (objectTexture(object) != texture)
            continue;
        for (const auto& slot : SceneObject::materialSlots()) {
            const TextureChannel channel = channelForSlot(object.channelFor(slot));
            if (channel == TextureChannel::None ||
                texture->textureChannels.value(channel).node != nodeId)
                continue;
            feeds = true;
            if (height && slot == QLatin1String("height") && object.visible)
                *height = true;
        }
    }
    return feeds;
}

void MainWindow::passTextureChannelsToViewer3D()
{
    auto viewer = this->view3DWidget->viewer;
    boundSceneTexture = sceneTexture();
    if (!document || !document->activeScene) {
        viewer->clearTextures();
        return;
    }
    const auto& objects = document->activeScene->objects;
    QList<TextureProjectPtr> background;
    for (int i = 0; i < objects.size(); ++i) {
        viewer->setObjectMaps(i, mapsFor(objects[i]));
        // Textures other than the one being edited render after it.
        const auto t = objectTexture(objects[i]);
        if (t && t != project && !background.contains(t))
            background.append(t);
    }
    if (objects.isEmpty())
        viewer->clearTextures();
    if (renderer)
        renderer->setBackgroundTextures(background);
}

static QString channelName(TextureChannel ch)
{
    switch (ch) {
    case TextureChannel::Albedo:
        return "Albedo";
    case TextureChannel::Normal:
        return "Normal";
    case TextureChannel::Metalness:
        return "Metalness";
    case TextureChannel::Roughness:
        return "Roughness";
    case TextureChannel::Height:
        return "Height";
    case TextureChannel::Alpha:
        return "Alpha";
    case TextureChannel::AO:
        return "AO";
    default:
        return "";
    }
}

void MainWindow::syncChannelLabelsToScene()
{
    if (!project || !graphWidget->scene)
        return;

    // clear all labels first
    for (auto& node : graphWidget->scene->nodes)
        node->setChannel("");

    // set labels from project state
    for (auto ch : project->textureChannels.keys()) {
        auto nodeId = project->textureChannels[ch].node;
        auto sceneNode = graphWidget->scene->nodes.value(nodeId);
        if (sceneNode)
            sceneNode->setChannel(channelName(ch));
    }
}

void MainWindow::setProject(TextureProjectPtr project)
{
    setDocument(TextureDocument::wrap(project));
}

QUndoStack* MainWindow::stackFor(const TextureProjectPtr& texture)
{
    auto* stack = textureStacks.value(texture);
    if (!stack) {
        stack = new QUndoStack(this);
        undoGroup->addStack(stack);
        connect(stack, &QUndoStack::cleanChanged, this, &MainWindow::onCleanChanged);
        textureStacks.insert(texture, stack);
    }
    return stack;
}

void MainWindow::setDocument(TextureDocumentPtr doc)
{
    catalogTextureId = -1;

    // Clear widget state from the old document
    this->view2DWidget->clearSelection();
    this->view3DWidget->viewer->clearTextures();
    this->view3DWidget->reRender();

    // Clean up old renderer before creating new one
    if (this->renderer) {
        this->graphWidget->setTextureRenderer(nullptr);
        this->view2DWidget->setTextureRenderer(nullptr);
        this->propWidget->setTextureRenderer(nullptr);
        this->variablesWidget->setTextureRenderer(nullptr);

        delete this->renderer;
        this->renderer = nullptr;
    }
    clearShaderPreview();
    delete previewRenderer;
    previewRenderer = nullptr;

    // A new history. The old texture stacks go with their textures.
    this->project.reset();
    undoStack = nullptr;
    undoGroup->setActiveStack(documentStack);
    for (auto* stack : std::as_const(textureStacks)) {
        undoGroup->removeStack(stack);
        delete stack;
    }
    textureStacks.clear();
    documentStack->clear();
    graphWidget->forgetScenes();

    if (this->document)
        disconnect(this->document.data(), nullptr, this, nullptr);
    this->document = doc;
    for (const auto& t : doc->textures)
        t->filePath = doc->filePath;

    renderer = new TextureRenderer();
    renderer->setTextures(doc->textures);
    connect(renderer, &TextureRenderer::graphicsReset, this, &MainWindow::onGraphicsReset);
    // A graph texture used as a node that can't render: its badge and the
    // Properties panel say why.
    connect(renderer, &TextureRenderer::instanceErrorChanged, this,
            [this](const QString& nodeId, const QString&) {
                graphWidget->syncInstanceNode(nodeId);
                if (auto node = propWidget->selectedNodePtr(); node && node->id == nodeId)
                    propWidget->refreshFromModel();
            });
    this->graphWidget->setTextureRenderer(renderer);
    this->view2DWidget->setTextureRenderer(renderer);
    // undo/redo of a property change has no propertyUpdated signal to kick the
    // render loop, so the commands need the renderer directly
    this->propWidget->setTextureRenderer(renderer);
    this->variablesWidget->setTextureRenderer(renderer);

    connect(renderer, &TextureRenderer::renderProgress,
            [this](int clean, int total) {
                progressBar->setMaximum(total == 0 ? 1 : total);
                progressBar->setValue(total == 0 ? 1 : clean);
                if (total == 0 || clean == total) {
                    statusLabel->setText("Ready");
                    QTimer::singleShot(0, this, &MainWindow::updateTextureThumbnail);

                    // The graph is fully evaluated: this is the first moment a
                    // freshly opened document is worth photographing.
                    if (thumbnailCapturePending) {
                        thumbnailCapturePending = false;
                        captureLauncherThumbnail(int(catalog::ThumbSource::Open));
                    }
                }
                else {
                    statusLabel->setText(
                        QString("Rendering %1 / %2").arg(clean).arg(total));
                }
            });

    // Update view3D textures when a node's texture is updated
    connect(renderer, &TextureRenderer::thumbnailGenerated,
            [this](const QString& nodeId, GLuint, const QPixmap&) {
                // Renders are of the texture being edited; node ids repeat
                // across textures (a duplicate), so only follow the objects
                // showing that texture.
                bool height = false;
                if (!this->project || !feedsSceneObject(this->project, nodeId, &height))
                    return;
                passTextureChannelsToViewer3D();
                // Same texture, new pixels: a displaced silhouette moved.
                if (height)
                    this->view3DWidget->viewer->invalidateShadows();
                this->view3DWidget->reRender();
            });
    // Textures scene objects show besides the one being edited.
    connect(renderer, &TextureRenderer::backgroundTextureRendered, this,
            [this](const TextureProjectPtr&) {
                passTextureChannelsToViewer3D();
                this->view3DWidget->viewer->invalidateShadows();
                this->view3DWidget->reRender();
            });

    // The document changes under the Project panel's commands, and their
    // undos: follow it.
    auto* d = doc.data();
    connect(d, &TextureDocument::texturesChanged, this, [this]() {
        if (renderer)
            renderer->setTextures(document->textures);
        updateWindowTitle();
    });
    connect(d, &TextureDocument::textureAdded, this,
            [this](const TextureProjectPtr& t, bool open) {
                t->filePath = document->filePath;
                if (open)
                    setActiveTexture(t);
            });
    connect(d, &TextureDocument::textureRemoved, this,
            [this](const TextureProjectPtr& t) {
                if (t == project && !document->textures.isEmpty())
                    setActiveTexture(document->entryTexture());
                if (renderer)
                    renderer->update(); // frees the removed texture's nodes
            });
    connect(d, &TextureDocument::assetRefsChanged, this,
            [this](const QList<TextureProjectPtr>& textures) {
                if (textures.contains(project)) {
                    propWidget->refreshFromModel();
                    variablesWidget->refresh();
                    view2DWidget->reRenderNode();
                }
                if (renderer)
                    renderer->update();
            });

    // The 3D view shows the active scene; follow its edits and undos.
    connect(d, &TextureDocument::sceneChanged, this, [this](const ScenePtr& scene) {
        if (scene == document->activeScene)
            applySceneToViewer();
        propWidget->sceneChanged(scene);
        updateWindowTitle();
    });
    connect(d, &TextureDocument::activeSceneChanged, this, [this]() {
        applySceneToViewer();
        if (propWidget->isShowingScene())
            propWidget->clearSelection();
    });

    // Shader textures (spec Part B). An edit recompiles the shader; the
    // nodes using it follow the compile (shaderCompiled).
    // Compiled once the edit is done: a rename changes the interface and the
    // code in one undo step, and compiling between the two would report an
    // error the user never made.
    // A graph texture's interface changed: the nodes using it follow.
    connect(d, &TextureDocument::instancesRebound, this, [this](const QString& id) {
        graphWidget->syncShaderNodes(id, false);
        propWidget->refreshFromModel();
        if (renderer)
            renderer->update();
    });
    connect(d, &TextureDocument::shaderChanged, this,
            [this](const TextureProjectPtr& shader, bool interfaceChanged) {
                const bool first = pendingShaderCompiles.isEmpty();
                pendingShaderCompiles[shader] |= interfaceChanged;
                if (first)
                    QTimer::singleShot(0, this, &MainWindow::compilePendingShaders);
            });
    connect(renderer, &TextureRenderer::shaderCompiled, this,
            [this](const QString& id, bool ok, const QList<ShaderProblem>&) {
                graphWidget->syncShaderNodes(id, !ok);
                showShaderProblems(id);
            });
    // Adding, removing or renaming a shader texture rebinds the nodes using
    // it (missing, or healed by an undo).
    auto resyncShader = [this](const TextureProjectPtr& t) {
        if (!t->isShader())
            return;
        graphWidget->syncShaderNodes(
            t->textureId, renderer && !renderer->shaderCompiledOk(t->textureId));
        propWidget->refreshFromModel();
        if (renderer)
            renderer->update();
    };
    connect(d, &TextureDocument::textureAdded, this, resyncShader);
    connect(d, &TextureDocument::textureRenamed, this,
            [this, resyncShader](const TextureProjectPtr& t) {
                resyncShader(t);
                if (t == shaderEditor->shader())
                    openShader(t, shaderEditor->contextNodeId(), false);
            });
    connect(d, &TextureDocument::textureRemoved, this,
            [this, resyncShader](const TextureProjectPtr& t) {
                if (t == shaderEditor->shader()) {
                    shaderEditor->clear();
                }
                if (t == previewShader)
                    clearShaderPreview();
                resyncShader(t);
            });
    shaderEditor->clear();
    shaderEditor->setDocument(doc, documentStack);

    projectPanel->setDocument(doc);
    scenePanel->setDocument(doc, documentStack);
    renderPanel->setDocument(doc, documentStack);
    boundSceneTexture.reset();
    setActiveTexture(doc->entryTexture());
    applySceneToViewer();
    documentStack->setClean();
    updateWindowTitle();
}

void MainWindow::setActiveTexture(const TextureProjectPtr& texture)
{
    // A shader texture isn't a graph to edit: it opens in the shader panels.
    if (!texture || texture == this->project || texture->isShader())
        return;

    // Leaving a texture: keep where its nodes were dragged.
    if (this->project)
        graphWidget->syncPositionsToModel();

    this->view2DWidget->clearSelection();
    this->view3DWidget->viewer->clearTextures();

    this->project = texture;
    this->syncedChannels = texture->textureChannels;

    // Tagged rather than only breadcrumbed so a crash event carries the graph
    // size and resolution it happened at, which is what the GTX 750 / 4K report
    // was missing.
    Telemetry::setTag("project.node_count",
                      std::to_string(texture->nodes.size()));
    Telemetry::setTag("texture.resolution",
                      std::to_string(texture->textureWidth));

    // Its own history, and the panels follow it.
    undoStack = stackFor(texture);
    this->graphWidget->setUndoStack(undoStack);
    this->propWidget->setUndoStack(undoStack);
    this->variablesWidget->setUndoStack(undoStack);
    if (!projectPanel->isAncestorOf(QApplication::focusWidget()))
        undoGroup->setActiveStack(undoStack);

    // The renderer keeps every texture's results; switching only changes
    // what it schedules.
    renderer->setProject(texture);

    this->graphWidget->setTextureProject(texture);
    this->syncChannelLabelsToScene();
    this->libraryWidget->setLibrary(texture->library);
    this->libraryWidget->setLibraryVersion(
        texture->libraryVersion,
        texture->libraryVersion == libVersionToString(currentLibVersion()));

    this->propWidget->clearSelection();
    this->propWidget->setProject(texture);
    this->propWidget->setScene(this->graphWidget->scene);
    this->variablesWidget->setProject(texture);

    passTextureChannelsToViewer3D();
    this->view3DWidget->reRender();
    projectPanel->setActiveTexture(texture);
    // Opened directly (not through a node): the trail starts here.
    if (!navigating) {
        navTrail = {NavStep{texture, QString()}};
        updateBreadcrumb();
    }

    renderer->update();
    updateWindowTitle();
}

void MainWindow::openThrough(const TextureProjectPtr& texture, const QString& nodeId)
{
    if (!texture || texture->isShader() || texture == project)
        return;
    if (navTrail.isEmpty() || navTrail.last().texture.toStrongRef() != project)
        navTrail = {NavStep{project, QString()}};
    navTrail.append(NavStep{texture, nodeId});
    navigating = true;
    setActiveTexture(texture);
    navigating = false;
    updateBreadcrumb();
}

void MainWindow::updateBreadcrumb()
{
    QStringList names;
    for (const auto& step : std::as_const(navTrail))
        if (auto t = step.texture.toStrongRef())
            names << t->name;
    graphWidget->setBreadcrumb(names);
}

void MainWindow::setupMenus()
{
    auto fileMenu = this->menuBar()->addMenu("File");
    fileMenu->addAction("Open Project", QKeySequence::Open,
                        [=]() { this->openProject(); });
    fileMenu->addAction("New Project", QKeySequence::New,
                        [=]() { this->newProject(); });
    fileMenu->addSeparator();
    fileMenu->addAction("Save", QKeySequence::Save,
                        [=]() { this->saveProject(); });
    fileMenu->addAction("Save As...", QKeySequence::SaveAs,
                        [=]() { this->saveProjectAs(); });
    fileMenu->addAction("Export as Legacy .texture...",
                        [=]() { this->exportLegacyTexture(); });
    fileMenu->addSeparator();

    recentFilesMenu = fileMenu->addMenu("Open Recent");
    connect(recentFilesMenu, &QMenu::aboutToShow, this,
            &MainWindow::updateRecentFilesMenu);

    auto editMenu = this->menuBar()->addMenu("Edit");
    auto undoAction = undoGroup->createUndoAction(this, tr("Undo"));
    undoAction->setShortcut(QKeySequence::Undo);
    editMenu->addAction(undoAction);
    auto redoAction = undoGroup->createRedoAction(this, tr("Redo"));
    redoAction->setShortcut(QKeySequence::Redo);
    editMenu->addAction(redoAction);
    // Connected after createUndo/RedoAction's own connection, so this runs
    // once the stack has moved.
    connect(undoAction, &QAction::triggered, this,
            [this]() { refreshAfterUndo(); });
    connect(redoAction, &QAction::triggered, this,
            [this]() { refreshAfterUndo(); });
    editMenu->addSeparator();

    // The graph owns these — their shortcuts are scoped to it, so Ctrl+C in a
    // property field still copies text. Reusing the actions here keeps the keys
    // visible in the menu without registering a second, ambiguous binding.
    editMenu->addAction(graphWidget->cutAction);
    editMenu->addAction(graphWidget->copyAction);
    editMenu->addAction(graphWidget->pasteAction);
    editMenu->addAction(graphWidget->deleteAction);

    auto examplesMenu = this->menuBar()->addMenu("Examples");

    // List of example texture files
    QStringList examples = {"Copper.texture",
                            "FoilGasket.texture",
                            "GoldLinedMarbleTiles.texture",
                            "Grass.texture",
                            "GrassyRock.texture",
                            "Grenade.texture",
                            "Sand.texture",
                            "Screws.texture",
                            "WoodenPlanks.texture",
                            "YellowTiles.texture"};

    for (const QString& example : examples) {
        // Remove .texture extension for display name
        QString displayName = example;
        displayName.replace(".texture", "");

        examplesMenu->addAction(displayName, [this, displayName]() {
            openExample(displayName);
        });
    }

    auto windowMenu = this->menuBar()->addMenu("Window");
    layouts->populateMenu(windowMenu);

    auto optionsMenu = this->menuBar()->addMenu("Help");
    optionsMenu->addAction("About", [this]() {
        AboutDialog dialog(this);
        dialog.exec();
    });

    optionsMenu->addSeparator();

    auto crashReportingAction =
        optionsMenu->addAction("Send Anonymous Crash Reports");
    crashReportingAction->setCheckable(true);
    crashReportingAction->setChecked(Telemetry::isAllowed());
    connect(crashReportingAction, &QAction::toggled, [](bool checked) {
        // Through Telemetry rather than straight to QSettings, so the change
        // takes effect now instead of on the next launch — and so toggling it
        // by hand counts as having answered the consent prompt.
        Telemetry::recordConsent(checked);
        Telemetry::setEnabled(checked);
    });

    // The launcher's gear menu writes the same setting, so the check can be
    // stale by the time this menu is opened.
    connect(optionsMenu, &QMenu::aboutToShow, this, [crashReportingAction]() {
        QSignalBlocker block(crashReportingAction);
        crashReportingAction->setChecked(Telemetry::isAllowed());
    });
}

void MainWindow::refreshAfterUndo()
{
    // Undo/redo changes values (and can replace node and variable objects)
    // behind the panels' backs.
    propWidget->refreshFromModel();
    variablesWidget->refresh();
}

void MainWindow::setupToolbar()
{
    // https://www.setnode.com/blog/right-aligning-a-button-in-a-qtoolbar/
    toolBar = this->addToolBar("main toolbar");
    toolBar->setObjectName("MainToolbar"); // styled in app.qss.in
    toolBar->setIconSize(QSize(14, 14)); // small, to sit level with the button text
    toolBar->setToolButtonStyle(Qt::ToolButtonTextBesideIcon);

    QWidget* spacer = new QWidget();
    spacer->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Expanding);

    // undo redo — plain "Undo"/"Redo" labels (not the createUndoAction text,
    // which appends the command name). Shortcuts stay on the Edit-menu actions
    // to avoid an ambiguous-shortcut clash.
    auto undoAction = new QAction(themedToolIcon(":/icons/undo.svg"), "Undo", this);
    undoAction->setEnabled(undoGroup->canUndo());
    connect(undoAction, &QAction::triggered, this, [this]() {
        undoGroup->undo();
        refreshAfterUndo();
    });
    connect(undoGroup, &QUndoGroup::canUndoChanged, undoAction,
            &QAction::setEnabled);
    toolBar->addAction(undoAction);

    auto redoAction = new QAction(themedToolIcon(":/icons/redo.svg"), "Redo", this);
    redoAction->setEnabled(undoGroup->canRedo());
    connect(redoAction, &QAction::triggered, this, [this]() {
        undoGroup->redo();
        refreshAfterUndo();
    });
    connect(undoGroup, &QUndoGroup::canRedoChanged, redoAction,
            &QAction::setEnabled);
    toolBar->addAction(redoAction);

    // spacer
    toolBar->addWidget(spacer);

    // Export button with dropdown menu
    auto exportBtn = new QToolButton(this);
    exportBtn->setText("Export");
    exportBtn->setIcon(themedToolIcon(":/icons/export.svg"));
    exportBtn->setToolButtonStyle(Qt::ToolButtonTextBesideIcon);

    auto directExportAction = new QAction("Export", this);
    directExportAction->setShortcut(QKeySequence("Ctrl+E"));
    connect(directExportAction, &QAction::triggered, this,
            &MainWindow::directExport);

    auto settingsAction = new QAction("Export Settings...", this);
    settingsAction->setShortcut(QKeySequence("Ctrl+Shift+E"));
    connect(settingsAction, &QAction::triggered, this,
            &MainWindow::showExportDialog);

    // The dropdown is a popup window of its own, so associate both actions
    // with the main window too or their shortcuts never fire.
    this->addAction(directExportAction);
    this->addAction(settingsAction);

    auto exportAllAction = new QAction("Export All Textures", this);
    exportAllAction->setShortcut(QKeySequence("Ctrl+Alt+E"));
    connect(exportAllAction, &QAction::triggered, this, &MainWindow::exportAllTextures);
    this->addAction(exportAllAction);

    auto exportMenu = new QMenu(this);
    exportMenu->addAction(exportAllAction);
    exportMenu->addSeparator();
    exportMenu->addAction(settingsAction);

    exportBtn->setDefaultAction(directExportAction);
    exportBtn->setMenu(exportMenu);
    exportBtn->setPopupMode(QToolButton::MenuButtonPopup);

    exportButtonAction = toolBar->addWidget(exportBtn);

    // behavior
    toolBar->setMovable(false);
}

/*
    https://github.com/githubuser0xFFFF/Qt-Advanced-Docking-System/issues/411
    https://github.com/githubuser0xFFFF/Qt-Advanced-Docking-System/issues/340

    pass ratios as fractions, the function handles the actual width calculation
    setWidgetRatiosInArea(myArea, { 1.0f/5.0f, 1.0f/5.0f, 1.0f/5.0f })
*/
void setWidgetRatiosInArea(ads::CDockAreaWidget* area,
                           const QList<float>& ratios)
{
    auto splitter = ads::internal::findParent<ads::CDockSplitter*>(area);
    if (splitter) {
        int width = splitter->width();

        QList<int> finalRatios;
        for (auto ratio : ratios) {
            finalRatios.append(ratio * width);
        }
        splitter->setSizes(finalRatios);
    }
}

void MainWindow::setupDocks()
{
    setDockNestingEnabled(true);

    // https://forum.qt.io/topic/3055/mainwindow-layout-problem-with-qdockwidget/17

    // graph goes in the center
    this->graphWidget = new GraphWidget();
    this->graphWidget->setUndoStack(undoStack);
    this->view2DWidget = new View2DWidget();
    this->view3DWidget = new View3DWidget();
    view3DWidget->suggestedFileName = [this]() {
        if (!document)
            return QString("render");
        const QString doc = document->name.isEmpty() ? QString("untitled") : document->name;
        const bool several = project && document->textures.size() > 1;
        return ExportNamer::expand(several ? "${project}_${texture}" : "${project}", doc,
                                   several ? project->name : QString(), QString());
    };

    auto graphArea =
        addDock("Graph", ads::CenterDockWidgetArea, graphWidget, nullptr);
    auto leftArea = addDock("2D View", ads::LeftDockWidgetArea,
                            this->view2DWidget, graphArea);

    this->propWidget = new PropertiesWidget();
    this->propWidget->setUndoStack(undoStack);
    propertiesDock = dockManager->createDockWidget("Properties");
    propertiesDock->setWidget(this->propWidget);
    auto rightArea = dockManager->addDockWidget(ads::RightDockWidgetArea,
                                                propertiesDock, graphArea);

    // Texture variables, tabbed with Properties.
    this->variablesWidget = new VariablesWidget();
    this->variablesWidget->setUndoStack(undoStack);
    variablesDock = dockManager->createDockWidget("Variables");
    variablesDock->setWidget(this->variablesWidget);
    dockManager->addDockWidgetTabToArea(variablesDock, rightArea);
    rightArea->setCurrentDockWidget(propertiesDock);

    this->libraryWidget = new LibraryWidget();
    connect(this->libraryWidget, &LibraryWidget::upgradeRequested, this,
            &MainWindow::upgradeCurrentProjectLibrary);
    setWidgetRatiosInArea(graphArea, {1.0f / 5, 3.0f / 5, 1.0f / 5});

    addDock("3D View", ads::BottomDockWidgetArea, this->view3DWidget, leftArea);
    auto libraryArea = addDock("Library", ads::BottomDockWidgetArea,
                               this->libraryWidget, rightArea);
    auto* libraryDock = libraryArea->currentDockWidget();

    // Everything the file holds (spec §A8), tabbed with the Library.
    projectPanel = new ProjectPanel();
    projectDock = dockManager->createDockWidget("Project");
    projectDock->setWidget(projectPanel);
    dockManager->addDockWidgetTabToArea(projectDock, libraryArea);
    libraryArea->setCurrentDockWidget(libraryDock);
    connectProjectPanel();

    // Final renders (spec §C5.4), tabbed with them too; the Presentation
    // layout puts it under the 3D view.
    renderPanel = new RenderPanel(view3DWidget->viewer);
    renderPanel->suggestedFileName = [this]() {
        // ${project}_${scene}_${camera}
        if (!document || !document->activeScene)
            return QString("render");
        const QString doc = document->name.isEmpty() ? QString("untitled") : document->name;
        QString name = doc + "_" + document->activeScene->name + "_" +
                       document->activeScene->camera().name;
        name.replace(QRegularExpression(R"([\\/:*?"<>|])"), "_");
        return name;
    };
    renderDock = dockManager->createDockWidget("Render");
    renderDock->setWidget(renderPanel);
    dockManager->addDockWidgetTabToArea(renderDock, libraryArea);
    auto* renderShortcut = new QAction("Render", this);
    renderShortcut->setShortcut(QKeySequence(Qt::Key_F12));
    renderShortcut->setShortcutContext(Qt::ApplicationShortcut);
    connect(renderShortcut, &QAction::triggered, this, [this]() {
        renderDock->toggleView(true);
        renderDock->raise();
        renderPanel->render();
    });
    addAction(renderShortcut);

    // The active presentation scene (spec §C5.2), tabbed with them too.
    scenePanel = new ScenePanel();
    sceneDock = dockManager->createDockWidget("Scene");
    sceneDock->setWidget(scenePanel);
    dockManager->addDockWidgetTabToArea(sceneDock, libraryArea);
    libraryArea->setCurrentDockWidget(libraryDock);
    connect(scenePanel, &ScenePanel::itemSelected, this,
            [this](SceneItemKind kind, const QString& id) {
                if (!document)
                    return;
                propWidget->setSceneItem(document, document->activeScene, kind, id,
                                         documentStack);
                selectedLightId = kind == SceneItemKind::Light ? id : QString();
                view3DWidget->viewer->setSelectedLight(viewLightIds.indexOf(selectedLightId));
                propertiesDock->setAsCurrentTab();
                undoGroup->setActiveStack(documentStack);
            });

    // The shader panels (spec §B5). Closed in the Graph layout; the Shader
    // layout arranges them (arrangeShaderLayout).
    shaderEditor = new ShaderEditorWidget();
    shaderEditorDock = dockManager->createDockWidget("Shader Editor");
    // The editor lays its parts out itself (the Interface pane scrolls).
    shaderEditorDock->setWidget(shaderEditor, ads::CDockWidget::ForceNoScrollArea);
    dockManager->addDockWidgetTabToArea(shaderEditorDock, graphArea);
    shaderEditorDock->toggleView(false);
    graphArea->setCurrentDockWidget(graphArea->dockWidget(0));
    // Esc in the shader panels: back to the graph.
    auto* back = new QShortcut(QKeySequence(Qt::Key_Escape), shaderEditor);
    back->setContext(Qt::WidgetWithChildrenShortcut);
    connect(back, &QShortcut::activated, this, [this]() {
        if (layouts && layouts->currentLayout() == QLatin1String("shader"))
            layouts->switchTo("graph");
    });

    auto* viewer = view3DWidget->viewer;
    // Orbiting, panning and zooming move the scene's camera. Not an undo
    // step, and not a change worth asking to save for.
    connect(viewer, &Viewer3D::cameraChanged, this, [this, viewer]() {
        if (!document || !document->activeScene)
            return;
        const auto c = viewer->camera();
        auto& camera = document->activeScene->camera();
        camera.yaw = c.yaw;
        camera.pitch = c.pitch;
        camera.distance = c.distance;
        camera.target = c.target;
    });
    // Turning the environment is an edit (one step per drag).
    // Picking and light placement in the viewport (spec §C5.3).
    connect(viewer, &Viewer3D::lightClicked, this, [this](int index) {
        if (index >= 0 && index < viewLightIds.size())
            scenePanel->select(SceneItemKind::Light, viewLightIds[index]);
    });
    connect(viewer, &Viewer3D::objectClicked, this, [this](int object, int index) {
        if (object == 1 && document && document->activeScene &&
            index < document->activeScene->objects.size())
            scenePanel->select(SceneItemKind::Object,
                               document->activeScene->objects.value(index).id);
        else if (object == 2)
            scenePanel->select(SceneItemKind::Floor);
    });
    connect(viewer, &Viewer3D::lightMoved, this,
            [this](int index, const QVector3D& position, bool) {
                if (index < 0 || index >= viewLightIds.size())
                    return;
                const QString id = viewLightIds[index];
                editSceneLight(id, "Move Light", "light.move." + id,
                               [&](SceneLight& l) { l.position = position; });
            });
    connect(viewer, &Viewer3D::placeLightRequested, this, &MainWindow::placeSelectedLight);

    connect(viewer, &Viewer3D::environmentRotated, this, [this](float rotation) {
        if (!document || !document->activeScene)
            return;
        const auto scene = document->activeScene;
        PresentationScene after = *scene;
        after.environmentRotation = std::remainder(rotation, 360.0f);
        documentStack->push(new SceneEditCommand(document, scene, *scene, after,
                                                 "Rotate Environment",
                                                 scene->id + "envRotation"));
    });
    connect(view3DWidget, &View3DWidget::presentRequested, this,
            [this]() { layouts->switchTo("presentation"); });

    setWidgetRatiosInArea(leftArea, {0.5f, 0.5f});
    setWidgetRatiosInArea(rightArea, {0.5f, 0.5f});

    QTimer::singleShot(0, this, [this]() { graphWidget->setFocus(); });
}

ads::CDockAreaWidget* MainWindow::addDock(const QString& title,
                                          ads::DockWidgetArea area,
                                          QWidget* widget,
                                          ads::CDockAreaWidget* areaWidget)
{
    // ads::CDockWidget* dockWidget = new ads::CDockWidget(title);
    ads::CDockWidget* dockWidget = dockManager->createDockWidget(title);
    if (widget != nullptr)
        dockWidget->setWidget(widget);

    auto newAreaWidget =
        dockManager->addDockWidget(area, dockWidget, areaWidget);

    return newAreaWidget;
}

QWidget* MainWindow::dialogParent()
{
    // The launcher is a top-level window, not a child of this one, so it has to
    // be named explicitly as the parent while it's the window on screen.
    if (launcher && launcher->isVisible())
        return launcher;

    return this;
}

void MainWindow::captureLauncherThumbnail(int source)
{
    CatalogService& catalog = CatalogService::instance();
    if (!catalog.isReady() || !project || project->filePath.isEmpty())
        return;

    auto* viewer = view3DWidget ? view3DWidget->viewer : nullptr;
    if (!viewer || !viewer->isValid())
        return;

    // The one moment the whole graph is evaluated and resident on the GPU, so
    // we just take the picture — no headless evaluator, no second GL context
    // (LAUNCHER_PRD.md §4). Whatever the user framed is what the card shows.
    // The offscreen path (spec §C5.4), always with a background.
    const QSize size = (QSizeF(viewer->size()) * viewer->devicePixelRatioF()).toSize();
    const QImage frame = viewer->renderImage(size, 1, true);
    if (frame.isNull())
        return;

    if (catalogTextureId < 0)
        return;

    catalog.captureThumbnail(catalogTextureId, frame,
                             static_cast<catalog::ThumbSource>(source));
}

void MainWindow::showLauncher()
{
    if (!launcher) {
        launcher = new LauncherWindow();

        connect(launcher, &LauncherWindow::newTextureRequested, this, [this]() {
            launcher->hide();
            newProject();
            showMaximized();
            raise();
            activateWindow();
        });

        // Routed through openProjectFromPath so the launcher inherits the
        // dirty-document prompt and the library-version upgrade dialog rather
        // than reimplementing either.
        connect(launcher, &LauncherWindow::openPathRequested, this,
                [this](const QString& path) {
                    const QString before = project ? project->filePath : QString();

                    // The card for the document that's already open: go back
                    // to it rather than reloading (which would drop its undo
                    // history and unsaved changes behind a save prompt).
                    if (!before.isEmpty() &&
                        QFileInfo(before).absoluteFilePath() ==
                            QFileInfo(path).absoluteFilePath()) {
                        launcher->hide();
                        showMaximized();
                        raise();
                        activateWindow();
                        return;
                    }

                    openProjectFromPath(path);

                    // openProjectFromPath bails out silently if the user
                    // cancels the save prompt or the file won't read; in that
                    // case leave the launcher up rather than dropping them into
                    // an editor they didn't ask for.
                    if (project && project->filePath == path && project->filePath != before) {
                        launcher->hide();
                        showMaximized();
                        raise();
                        activateWindow();
                    }
                });

        connect(launcher, &LauncherWindow::openDialogRequested, this, [this]() {
            openProject();
            if (project && !project->filePath.isEmpty()) {
                launcher->hide();
                showMaximized();
                raise();
                activateWindow();
            }
        });

        connect(launcher, &LauncherWindow::closeRequested, this, [this]() {
            launcher->hide();
            showMaximized();
            raise();
            activateWindow();
        });
    }

    // Files may have moved, appeared or been edited since startup (PRD §6.2).
    // No-op while one is already running; the launcher refreshes on
    // catalogChanged when it finishes.
    CatalogService::instance().reconcileAsync();

    launcher->setQuitting(false);
    launcher->setHasDocument(project && !project->filePath.isEmpty());
    launcher->setOpenPath(project ? project->filePath : QString());
    launcher->show();
    launcher->raise();
    launcher->activateWindow();
}

static const QString kOpenFileFilter =
    "TextureLab Files (*.tlab *.texture);;TextureLab Project (*.tlab);;"
    "Legacy TextureLab File (*.texture)";

static bool isProjectFilePath(const QString& path)
{
    return path.endsWith(".tlab", Qt::CaseInsensitive) ||
           path.endsWith(".texture", Qt::CaseInsensitive);
}

void MainWindow::openProject()
{
    // openProjectFromPath() asks to save; asking here too prompted twice.
    auto filePath = QFileDialog::getOpenFileName(dialogParent(), "Open Texture File", "",
                                                 kOpenFileFilter);

    if (filePath.isNull() || filePath.isEmpty())
        return;

    openProjectFromPath(filePath);
}

// Upgrade-prompt paragraph naming the nodes in this file that won't look
// exactly the same afterwards; empty when there are none.
static QString lookChangeNote(const LibraryVersionMigrator& migrator)
{
    const QStringList nodes = migrator.nodesThatLookDifferent();
    if (nodes.isEmpty())
        return QString();
    return QString("\n\nThese nodes will look different after upgrading and "
                   "may need adjusting: %1.")
        .arg(nodes.join(", "));
}

bool MainWindow::openExample(const QString& name)
{
    if (!promptSaveIfDirty())
        return false;
    // Examples open at the current library version, so every node (texture
    // nodes, Graph Input) is there to try. The bundled files stay as they
    // are: they double as render fixtures.
    auto read = tlab::readFile(":examples/" + name + ".texture");
    if (!read.ok)
        return false;
    for (auto& t : read.textures) {
        if (t.isShader)
            continue;
        LibraryVersionMigrator migrator(t.graph);
        if (migrator.needsMigration() && migrator.nodesThatLookDifferent().isEmpty())
            t.graph = migrator.migrate();
    }
    auto project = Project::loadDocument(read)->entryTexture();
    if (!project)
        return false;
    project->name = name;
    project->filePath.clear(); // never saved over the bundled file
    auto doc = TextureDocument::wrap(project);
    doc->name = name;
    setDocument(doc);
    return true;
}

void MainWindow::openProjectFromPath(const QString& filePath)
{
    if (!promptSaveIfDirty())
        return;

    // A .tlab package or a legacy .texture, told apart by content. Never bind
    // a document we couldn't read to the real path: one Ctrl+S would
    // overwrite the (possibly recoverable) file with an empty project.
    auto read = tlab::readFile(filePath);
    if (!read.ok) {
        QMessageBox::warning(dialogParent(), "Open Texture",
                             read.error + "\n\n" + filePath);
        return;
    }
    // A file from a newer TextureLab would otherwise be read as the current
    // library version, its unknown nodes dropped, and re-saved as such.
    for (const auto& t : read.textures) {
        auto versionStr = t.graph["libraryVersion"].toString();
        if (!versionStr.isEmpty() && !isKnownLibVersionString(versionStr)) {
            QMessageBox::warning(
                dialogParent(), "Open Texture",
                QString("This texture uses library version \"%1\", which is "
                        "newer than this version of TextureLab supports.\n\n"
                        "Update TextureLab to open it.")
                    .arg(versionStr));
            return;
        }
    }

    // One question for the whole file. Textures keep their own library
    // version (spec §A4), so only the outdated ones change.
    // Shader textures have no node library (nor a libraryVersion): only
    // graph textures are counted and upgraded.
    const QList<int> outdated = tlab::outdatedTextures(read);
    int graphTextures = 0;
    for (const auto& t : read.textures)
        graphTextures += t.isShader ? 0 : 1;
    if (!outdated.isEmpty()) {
        const int first = outdated.contains(read.entryIndex) ? read.entryIndex
                                                             : outdated.first();
        LibraryVersionMigrator migrator(read.textures[first].graph);
        QStringList chain;
        chain << libVersionToString(migrator.sourceVersion());
        for (auto v : migrator.versionsCrossed())
            chain << libVersionToString(v);

        QStringList lookNotes;
        for (int i : outdated)
            lookNotes << LibraryVersionMigrator(read.textures[i].graph).nodesThatLookDifferent();
        lookNotes.removeDuplicates();
        const QString lookNote =
            lookNotes.isEmpty()
                ? QString()
                : QString("\n\nThese nodes will look different after upgrading "
                          "and may need adjusting: %1.")
                      .arg(lookNotes.join(", "));

        const QString which =
            graphTextures == 1
                ? QString("This texture was created with library version %1.")
                      .arg(libVersionToString(migrator.sourceVersion()))
                : QString("%1 of the %2 textures in this file use an older "
                          "library version (%3).")
                      .arg(outdated.size())
                      .arg(graphTextures)
                      .arg(libVersionToString(migrator.sourceVersion()));

        auto choice = QMessageBox::question(
            dialogParent(), "Upgrade Texture?",
            QString("%1\n\nUpgrade to %2 (%3) to use the latest nodes and "
                    "improvements?%4")
                .arg(which, libVersionToString(migrator.targetVersion()),
                     chain.join(" → "), lookNote),
            QMessageBox::Yes | QMessageBox::No, QMessageBox::Yes);

        if (choice == QMessageBox::Yes)
            for (int i : outdated)
                read.textures[i].graph =
                    LibraryVersionMigrator(read.textures[i].graph).migrate();
    }

    QStringList skippedTypes;
    auto doc = Project::loadDocument(read, &skippedTypes);
    doc->filePath = filePath;
    doc->name = QFileInfo(filePath).completeBaseName();
    if (doc->textures.size() == 1 && read.name.isEmpty())
        doc->textures.first()->name = doc->name;
    auto project = doc->entryTexture();

    // Deliberately no file name or path: the consent prompt promises counts and
    // settings, not what the user is working on.
    Telemetry::breadcrumb("project", "opened",
                          {{"node_count", (int64_t)project->nodes.size()},
                           {"resolution", (int64_t)project->textureWidth},
                           {"textures", (int64_t)doc->textures.size()},
                           {"library_version",
                            project->libraryVersion.toStdString()}});
    setDocument(doc);
    addToRecentFiles(filePath);

    if (!skippedTypes.isEmpty()) {
        skippedTypes.removeDuplicates();
        QMessageBox::warning(
            dialogParent(), "Open Texture",
            QString("Some nodes in this texture aren't supported by this "
                    "version of TextureLab:\n\n%1\n\nThey aren't shown or "
                    "rendered, but they're kept: saving writes them back "
                    "into the file unchanged.")
                .arg(skippedTypes.join(", ")));
    }

    // The shared entry point for the Open dialog, the recent-files menu, and
    // drag-and-drop, so one hook here covers all three (LAUNCHER_PRD.md §6.1).
    catalogTextureId = CatalogService::instance().recordOpened(project, filePath);

    // Can't grab yet: opening kicks off an asynchronous render and the viewport
    // is still showing the previous document (or nothing). Captured when
    // renderProgress reports every node clean.
    thumbnailCapturePending = true;
}

void MainWindow::dragEnterEvent(QDragEnterEvent* event)
{
    if (!event->mimeData()->hasUrls()) {
        event->ignore();
        return;
    }

    for (const auto& url : event->mimeData()->urls()) {
        if (url.isLocalFile() && isProjectFilePath(url.toLocalFile())) {
            event->acceptProposedAction();
            return;
        }
    }
    event->ignore();
}

void MainWindow::dropEvent(QDropEvent* event)
{
    for (const auto& url : event->mimeData()->urls()) {
        if (!url.isLocalFile())
            continue;

        auto filePath = url.toLocalFile();
        if (!isProjectFilePath(filePath))
            continue;

        event->acceptProposedAction();
        openProjectFromPath(filePath);
        return;
    }

    event->ignore();
}

void MainWindow::upgradeCurrentProjectLibrary()
{
    if (!this->project)
        return;

    // Round-trip through the same JSON the file format uses, so the live
    // "Upgrade" button in the Library dock goes through the exact same
    // pure-JSON migration path as opening a legacy file does.
    graphWidget->syncPositionsToModel();
    auto json = Project::saveTextureJson(this->project);

    LibraryVersionMigrator migrator(json);
    if (!migrator.needsMigration())
        return;

    auto choice = QMessageBox::warning(
        dialogParent(), "Upgrade Library Version?",
        "Upgrading the library version is irreversible and clears the "
        "undo/redo history for this session.\n\n"
        "Save your project (or save a copy) first if you want to keep the "
        "ability to go back to the current version." +
            lookChangeNote(migrator) + "\n\nContinue with the upgrade?",
        QMessageBox::Yes | QMessageBox::Cancel, QMessageBox::Cancel);

    if (choice != QMessageBox::Yes)
        return;

    auto old = this->project;
    auto newProject = Project::loadTextureFromJson(migrator.migrate());
    newProject->name = old->name;
    newProject->filePath = old->filePath;
    newProject->textureId = old->textureId;
    newProject->packageEntry = old->packageEntry;

    // Swap it in place. Its history is gone (the warning says so), and the
    // document's too: those commands hold the old texture object.
    const int index = int(document->textures.indexOf(old));
    document->textures[index] = newProject;
    // It belongs to the document now: its texture nodes find the textures
    // they use, and graphs using it find the new object.
    newProject->document = document.data();
    for (const auto& node : std::as_const(newProject->nodes))
        document->bindInstance(newProject, node);
    document->syncShaderInstances(newProject->textureId);
    renderer->setTextures(document->textures);
    if (auto* stack = textureStacks.take(old)) {
        undoGroup->removeStack(stack);
        stack->deleteLater();
    }
    documentStack->clear();
    graphWidget->forgetScene(old);
    this->project.reset(); // so setActiveTexture doesn't sync the old graph
    setActiveTexture(newProject);
    projectPanel->refresh();

    // The file on disk is still the old version, so make sure closing
    // prompts to save.
    markDocumentDirty();
}

void MainWindow::newProject()
{
    if (!promptSaveIfDirty())
        return;
    Telemetry::breadcrumb("project", "new project");
    setProject(TextureProject::createEmpty());
    document->name = "untitled";
    updateWindowTitle();
}

void MainWindow::saveProject()
{
    // A legacy .texture (or an example, or a new texture) is saved as a .tlab
    // next to it, never over it (spec §A9).
    if (document->filePath.isEmpty() || !document->package.fromPackage) {
        saveProjectAs();
        return;
    }
    saveProjectTo(document->filePath);
}

void MainWindow::saveProjectAs()
{
    // Suggest the current name as a .tlab, in the current file's folder.
    QString suggestion;
    if (!document->filePath.isEmpty()) {
        const QFileInfo info(document->filePath);
        suggestion = info.absoluteDir().filePath(info.completeBaseName() + ".tlab");
    }
    else if (!document->name.isEmpty()) {
        suggestion = document->name + ".tlab";
    }

    QString filePath = QFileDialog::getSaveFileName(
        this, "Save Texture As...", suggestion, "TextureLab Project (*.tlab)");

    if (filePath.isEmpty())
        return;

    if (!filePath.endsWith(".tlab", Qt::CaseInsensitive))
        filePath += ".tlab";

    saveProjectTo(filePath);
}

void MainWindow::exportLegacyTexture()
{
    if (!project)
        return;
    // Allowed while the texture uses no format features (spec §A4.1): a
    // shader node, a graph input or a second output has no .texture form.
    if (!tlab::graphFeatures(*project).isEmpty()) {
        const bool shaders = std::any_of(project->nodes.begin(), project->nodes.end(),
                                         [](const TextureNodePtr& n) {
                                             return n && n->isTextureInstance();
                                         });
        QMessageBox::information(
            this, "Export as Legacy .texture",
            QString("\"%1\" uses %2, which a .texture file can't hold. Save it as a "
                    ".tlab instead.")
                .arg(project->name,
                     shaders ? QStringLiteral("shader textures")
                             : QStringLiteral("graph inputs or several outputs")));
        return;
    }
    // A .texture holds one texture: the active one.
    if (document->graphTextureCount() > 1) {
        auto choice = QMessageBox::information(
            this, "Export as Legacy .texture",
            QString("A .texture file holds a single texture, so only \"%1\" "
                    "will be exported.")
                .arg(project->name),
            QMessageBox::Ok | QMessageBox::Cancel, QMessageBox::Ok);
        if (choice != QMessageBox::Ok)
            return;
    }
    QString suggestion = (document->graphTextureCount() > 1 ? project->name : document->name) +
                         ".texture";
    if (!document->filePath.isEmpty()) {
        const QFileInfo info(document->filePath);
        suggestion = info.absoluteDir().filePath(QFileInfo(suggestion).fileName());
    }
    QString filePath = QFileDialog::getSaveFileName(
        this, "Export as Legacy .texture", suggestion,
        "Legacy TextureLab File (*.texture)");
    if (filePath.isEmpty())
        return;
    if (!filePath.endsWith(".texture", Qt::CaseInsensitive))
        filePath += ".texture";

    graphWidget->syncPositionsToModel();
    // Exporting doesn't change what "Saved values" means for this document.
    const auto savedValues = project->savedVariableValues;
    project->exportFilePattern = document->exportFilePattern;
    project->exportDestination = document->exportDestination;
    const QByteArray bytes = Project::saveTexture(project);
    project->savedVariableValues = savedValues;

    QSaveFile file(filePath);
    if (!file.open(QIODevice::WriteOnly) || file.write(bytes) < 0 || !file.commit()) {
        QMessageBox::warning(this, "Export as Legacy .texture",
                             QString("Could not write:\n%1\n\n%2")
                                 .arg(filePath, file.errorString()));
    }
}

QByteArray MainWindow::grabPackageThumbnail()
{
    auto* viewer = view3DWidget ? view3DWidget->viewer : nullptr;
    if (!viewer || !viewer->isValid())
        return QByteArray();
    // Square, from the offscreen path, always with a background.
    const QImage frame = viewer->renderImage(QSize(256, 256), 2, true);
    if (frame.isNull())
        return QByteArray();
    QByteArray png;
    QBuffer buffer(&png);
    buffer.open(QIODevice::WriteOnly);
    frame.save(&buffer, "PNG");
    return png;
}

bool MainWindow::saveProjectTo(const QString& filePath)
{
    graphWidget->syncPositionsToModel();

    Telemetry::breadcrumb("project", "saved",
                          {{"node_count", (int64_t)project->nodes.size()},
                           {"textures", (int64_t)document->textures.size()},
                           {"resolution", (int64_t)project->textureWidth}});

    // The document's name is the file's; set before serializing. A
    // single-texture document's texture follows it, as a .texture's did.
    const QString previousName = document->name;
    const QString newName = QFileInfo(filePath).completeBaseName();
    auto only = document->textures.size() == 1 ? document->textures.first()
                                               : TextureProjectPtr();
    const QString previousTextureName = only ? only->name : QString();
    document->name = newName;
    if (only && (only->name == previousName || only->name == "untitled"))
        only->name = newName;

    // The 3D view shows the active texture; it's the file's thumbnail only
    // when that's the entry texture. Otherwise the previous one is kept.
    const QByteArray thumbnail =
        project == document->entryTexture() ? grabPackageThumbnail() : QByteArray();
    auto written = tlab::write(*document, thumbnail, QCoreApplication::applicationVersion());

    // QSaveFile writes to a temp file and renames on commit(), so a failed
    // write (read-only location, full disk) leaves the existing file intact.
    QSaveFile file(filePath);
    if (!written.ok || !file.open(QIODevice::WriteOnly) ||
        file.write(written.bytes) < 0 || !file.commit()) {
        document->name = previousName;
        if (only)
            only->name = previousTextureName;
        QMessageBox::warning(this, "Save Texture",
                             QString("Could not save the texture to:\n%1\n\n%2")
                                 .arg(filePath, written.ok ? file.errorString()
                                                           : written.error));
        return false;
    }

    // Only adopt the new path once the write has succeeded.
    document->filePath = filePath;
    for (const auto& t : document->textures)
        t->filePath = filePath;
    tlab::markSaved(document->package, filePath, written);

    markDocumentSaved();
    projectPanel->refresh(); // names, and unused "auto" images are gone
    addToRecentFiles(filePath);
    catalogTextureId =
        CatalogService::instance().recordSaved(document->entryTexture(), filePath);
    captureLauncherThumbnail(int(catalog::ThumbSource::Save));
    return true;
}

void MainWindow::showExportDialog()
{
    if (!this->exportDialog) {
        this->exportDialog = new ExportDialog(this);
        // Export settings are saved in the file but aren't undoable; make
        // sure closing still prompts.
        connect(this->exportDialog, &ExportDialog::settingsChanged, this,
                [this]() { markDocumentDirty(); });
    }

    if (this->document) {
        this->exportDialog->setDocument(this->document);
    }

    this->exportDialog->show();
    this->exportDialog->raise();
    this->exportDialog->activateWindow();
}

void MainWindow::directExport()
{
    // Check if we have a valid project
    if (!this->project) {
        showExportDialog();
        return;
    }

    // If no export destination is set, prompt for one
    if (document->exportDestination.isEmpty()) {
        QString dir = QFileDialog::getExistingDirectory(
            this, "Select Export Destination", "",
            QFileDialog::ShowDirsOnly | QFileDialog::DontResolveSymlinks);

        if (dir.isEmpty()) {
            // User cancelled
            return;
        }

        // Save destination to project (saved in the file, so mark dirty)
        document->exportDestination = dir;
        markDocumentDirty();

        // Also update dialog if it exists
        if (this->exportDialog) {
            this->exportDialog->setDocument(this->document);
        }
    }

    // Perform export with project settings
    handleExport(document->exportDestination, document->exportFilePattern);
}

void MainWindow::exportAllTextures()
{
    if (!document)
        return;
    if (document->exportDestination.isEmpty()) {
        directExport(); // asks for the folder, then exports the active one
        return;
    }
    handleExport(document->exportDestination, document->exportFilePattern, true);
}

// The output nodes of a texture, in a stable order (by position, top to
// bottom), so numbering duplicates is repeatable.
static QVector<TextureNodePtr> outputNodesOf(const TextureProjectPtr& texture)
{
    QVector<TextureNodePtr> nodes;
    for (auto& node : texture->nodes)
        if (node && node->title == "Output")
            nodes.append(node);
    std::stable_sort(nodes.begin(), nodes.end(), [](const auto& a, const auto& b) {
        return a->pos.y() != b->pos.y() ? a->pos.y() < b->pos.y()
                                        : a->pos.x() < b->pos.x();
    });
    return nodes;
}

void MainWindow::handleExport(const QString& destination,
                              const QString& pattern, bool allTextures)
{
    // The destination path is deliberately not recorded — only the shape of
    // the export.
    Telemetry::breadcrumb("export", "export started",
                          {{"resolution", (int64_t)(this->project
                                                        ? this->project->textureWidth
                                                        : 0)},
                           {"all_textures", allTextures},
                           {"pattern", pattern.toStdString()}});
    if (!this->project || !this->renderer) {
        QMessageBox::warning(this, "Export Error",
                             "No project loaded or renderer not initialized.");
        return;
    }
    if (!this->renderer->ctx) {
        QMessageBox::warning(this, "Export Error",
                             "Renderer context not initialized.");
        return;
    }

    const QList<TextureProjectPtr> textures =
        allTextures ? document->graphTextures() : QList<TextureProjectPtr>{project};
    bool anyOutputs = false;
    for (const auto& t : textures)
        anyOutputs = anyOutputs || !outputNodesOf(t).isEmpty();
    if (!anyOutputs) {
        QMessageBox::information(this, "Export",
                                 allTextures ? "No output nodes found in any texture."
                                             : "No output nodes found in the project.");
        return;
    }

    graphWidget->syncPositionsToModel();
    TextureRenderer* r = this->renderer;
    const TextureProjectPtr active = this->project;

    // Names are unique across the whole run (spec §A7.8): exporting every
    // texture with a pattern that doesn't tell them apart numbers the
    // later ones rather than overwriting.
    ExportNamer namer;
    Exporter exporter;
    int successCount = 0;
    QStringList failures; // "file: reason", shown to the user
    bool cancelled = false;

    for (const auto& texture : textures) {
        const auto outputNodes = outputNodesOf(texture);
        if (outputNodes.isEmpty())
            continue;

        // The renderer only schedules the texture it's pointed at; render
        // this one, then go back.
        r->setProject(texture);

        // Rendering is incremental and asynchronous, so right after an edit
        // (or straight after opening) some outputs still hold stale or
        // partial results. Wait for the graph to settle rather than
        // exporting those.
        r->update();
        if (!r->isRenderComplete()) {
            QProgressDialog progress(
                QString("Waiting for \"%1\" to finish rendering...").arg(texture->name),
                "Cancel", 0, 0, this);
            progress.setWindowModality(Qt::WindowModal);
            progress.setMinimumDuration(300);

            QEventLoop loop;
            auto done = connect(r, &TextureRenderer::renderProgress, &loop,
                                [&loop, r](int, int) {
                                    if (r->isRenderComplete())
                                        loop.quit();
                                });
            connect(&progress, &QProgressDialog::canceled, &loop, &QEventLoop::quit);
            if (!r->isRenderComplete())
                loop.exec();
            disconnect(done);

            // Cancelled, or the document was swapped out from under us.
            if (this->renderer != r || !r->isRenderComplete()) {
                cancelled = true;
                break;
            }
        }

        // Store the previous context to restore it later
        QOpenGLContext* previousContext = QOpenGLContext::currentContext();
        QSurface* previousSurface =
            previousContext ? previousContext->surface() : nullptr;
        r->ctx->makeCurrent(r->surface);

        for (auto& node : outputNodes) {
            // Get the output name from the node's property
            QString outputName = "";
            if (node->hasProp("name"))
                outputName = node->getProp("name")->getValue().toString();
            if (outputName.isEmpty())
                outputName = "output";

            // Get precision setting (0 = 8-bit, 1 = 16-bit)
            int precision = 0;
            if (node->hasProp("precision"))
                precision = node->getProp("precision")->getValue().toInt();

            // Get components setting (0=RGBA, 1=RGB, 2=R, 3=G, 4=B, 5=A)
            int components = 0;
            if (node->hasProp("components"))
                components = node->getProp("components")->getValue().toInt();

            const QString baseName =
                ExportNamer::expand(pattern, document->name, texture->name, outputName);
            const QString filename = namer.claim(baseName) + ".png";
            const QString fullPath = destination + "/" + filename;

            QOpenGLFramebufferObject* rendered = r->nodeFramebuffer(node);
            if (!rendered) {
                failures << QString("%1: not rendered").arg(filename);
                continue;
            }
            ExportResult result = exporter.exportTexture(rendered, fullPath,
                                                         precision, components);
            if (result.success)
                successCount++;
            else
                failures << QString("%1: %2").arg(filename, result.errorMessage);
        }

        if (previousContext && previousSurface)
            previousContext->makeCurrent(previousSurface);
        else
            r->ctx->doneCurrent();
    }

    if (this->renderer == r) {
        r->setProject(active);
        r->update();
    }
    const QStringList renamed = namer.renamed();

    if (cancelled) {
        Telemetry::breadcrumb("export", "export cancelled while rendering");
        if (successCount == 0)
            return;
    }

    Telemetry::breadcrumb("export", "export finished",
                          {{"exported", (int64_t)successCount},
                           {"failed", (int64_t)failures.size()},
                           {"renamed", (int64_t)renamed.size()}});

    QString message =
        QString("Exported %1 file(s) to:\n%2").arg(successCount).arg(destination);

    if (!renamed.isEmpty())
        message += "\n\nSome outputs share a name, so these were numbered:\n" +
                   renamed.join("\n");

    if (!failures.isEmpty()) {
        message += QString("\n\n%1 file(s) failed:\n").arg(failures.size()) +
                   failures.join("\n");
        QMessageBox::warning(this, "Export", message);
        return;
    }

    QMessageBox::information(this, "Export", message);
}

void MainWindow::addToRecentFiles(const QString& filePath)
{
    QSettings settings;
    QStringList files = settings.value("recentFiles").toStringList();
    files.removeAll(filePath);
    files.prepend(filePath);
    while (files.size() > MaxRecentFiles)
        files.removeLast();
    settings.setValue("recentFiles", files);
}

void MainWindow::updateRecentFilesMenu()
{
    recentFilesMenu->clear();

    // Reads through to the catalog index rather than QSettings, so this menu
    // and the launcher can't disagree about what you opened last. QSettings is
    // still written by addToRecentFiles() as a fallback for the case where the
    // index failed to open.
    QStringList files;
    CatalogService& catalog = CatalogService::instance();

    if (catalog.isReady()) {
        catalog::Query query;
        query.filter = catalog::Filter::Recents;
        query.sort = catalog::SortKey::Opened;
        query.ascending = false;
        query.limit = MaxRecentFiles;

        for (const catalog::TextureRecord& rec : catalog.index().list(query))
            files << rec.path;
    }
    else {
        files = QSettings().value("recentFiles").toStringList();
    }

    for (const QString& filePath : files) {
        QFileInfo info(filePath);
        auto action =
            recentFilesMenu->addAction(info.fileName(), [this, filePath]() {
                openProjectFromPath(filePath);
            });
        action->setToolTip(filePath);
    }

    if (files.isEmpty())
        recentFilesMenu->addAction("No recent files")->setEnabled(false);

    recentFilesMenu->addSeparator();
    recentFilesMenu->addAction("Clear Recent Files", [this]() {
        QSettings().remove("recentFiles");

        // Clearing the menu must not delete the user's stars, tags, or the
        // textures themselves — only forget when they were last opened. The
        // launcher keeps showing them under All.
        CatalogService& catalog = CatalogService::instance();
        if (catalog.isReady())
            catalog.index().clearRecents();
    });
}

void MainWindow::onCleanChanged(bool)
{
    updateWindowTitle();
}

bool MainWindow::isDocumentClean() const
{
    if (!documentStack->isClean())
        return false;
    for (auto* stack : textureStacks)
        if (!stack->isClean())
            return false;
    return true;
}

void MainWindow::markDocumentDirty()
{
    documentStack->resetClean();
    updateWindowTitle();
}

void MainWindow::markDocumentSaved()
{
    documentStack->setClean();
    for (auto* stack : std::as_const(textureStacks))
        stack->setClean();
    updateWindowTitle();
}

void MainWindow::updateWindowTitle()
{
    if (!document)
        return;
    // "Bricks - TextureLab", or "Bricks › Mortar - TextureLab" once the file
    // holds more than one texture.
    QString title = document->name;
    if (project && document->textures.size() > 1)
        title += QString::fromUtf8(" \u203a ") + project->name;
    title += " - TextureLab";
    setWindowTitle(isDocumentClean() ? title : "*" + title);
}

bool MainWindow::promptSaveIfDirty()
{
    if (isDocumentClean())
        return true;

    QString name = document ? document->name : "Untitled";
    auto choice = QMessageBox::question(
        dialogParent(), "Unsaved Changes",
        QString("Save changes to \"%1\" before continuing?").arg(name),
        QMessageBox::Save | QMessageBox::Discard | QMessageBox::Cancel);

    if (choice == QMessageBox::Save) {
        saveProject();
        return isDocumentClean(); // false if save was cancelled
    }
    return choice == QMessageBox::Discard;
}

void MainWindow::closeEvent(QCloseEvent* event)
{
    if (!promptSaveIfDirty()) {
        // Quit cancelled from the save prompt: the launcher should go back to
        // returning to the editor when closed.
        if (launcher)
            launcher->setQuitting(false);
        event->ignore();
        return;
    }
    event->accept();
    layouts->save();

    // Closing the editor quits, even if the launcher is up; otherwise the
    // launcher stays open, and closing it reopens the editor — no way out.
    if (launcher) {
        launcher->setQuitting(true);
        launcher->close();
    }
}

void MainWindow::showEvent(QShowEvent* event)
{
    QMainWindow::showEvent(event);
    // The first time the editor appears (it starts hidden behind the
    // launcher): once it has its real size, record the default layout and
    // put back the user's saved one.
    if (!layouts->isReady())
        QTimer::singleShot(0, this, [this]() {
            layouts->captureDefaultsAndRestore();
            layoutsRestored = true;
        });
}

bool MainWindow::eventFilter(QObject* watched, QEvent* event)
{
    if (watched == qApp && event->type() == QEvent::Quit && launcher)
        launcher->setQuitting(true);
    return QMainWindow::eventFilter(watched, event);
}

MainWindow::~MainWindow()
{
    // The undo stacks are children, deleted after this body runs, and a stack
    // with unsaved edits announces cleanChanged as it goes. By then this is
    // no longer a MainWindow, so nothing of ours may still be listening.
    for (auto* stack : findChildren<QUndoStack*>(Qt::FindDirectChildrenOnly))
        disconnect(stack, nullptr, this, nullptr);
    if (this->renderer) {
        delete this->renderer;
        this->renderer = nullptr;
    }
}
// --- Project panel ----------------------------------------------------------

// Where an asset is used, for Usages and the delete warning.
static QString describeAssetSite(const TextureDocument& doc, const AssetRefSite& site)
{
    QString where;
    switch (site.kind) {
    case AssetRefSite::SceneMesh:
    case AssetRefSite::SceneEnvironment: {
        auto scene = doc.sceneById(site.owner);
        return QString::fromUtf8("Scene %1 › %2")
            .arg(scene ? scene->name : site.owner,
                 site.kind == AssetRefSite::SceneMesh ? QStringLiteral("model")
                                                      : QStringLiteral("environment"));
    }
    case AssetRefSite::NodeProp: {
        auto node = site.texture->nodes.value(site.owner);
        where = node ? node->title : site.owner;
        break;
    }
    case AssetRefSite::Variable:
        if (auto var = site.texture->getVariableById(site.owner))
            where = "Variable " + var->displayName();
        break;
    case AssetRefSite::Preset:
        if (auto preset = site.texture->presetById(site.owner))
            where = "Preset " + preset->name;
        break;
    case AssetRefSite::SavedValue:
        where = "a saved variable value";
        break;
    }
    return QString::fromUtf8("%1 › %2").arg(site.texture->name, where);
}

void MainWindow::connectProjectPanel()
{
    auto* p = projectPanel;
    connect(p, &ProjectPanel::textureActivated, this, [this](const TextureProjectPtr& t) {
        if (t && t->isShader())
            openShader(t, QString(), true);
        else
            setActiveTexture(t);
    });
    connect(p, &ProjectPanel::newTextureRequested, this, &MainWindow::addNewTexture);
    connect(p, &ProjectPanel::duplicateTextureRequested, this,
            &MainWindow::duplicateTexture);
    connect(p, &ProjectPanel::deleteTextureRequested, this, &MainWindow::deleteTexture);
    connect(p, &ProjectPanel::renameTextureRequested, this,
            [this](const TextureProjectPtr& t, const QString& name) {
                const QString unique = document->uniqueTextureName(name, t);
                if (unique != t->name)
                    documentStack->push(new RenameTextureCommand(document, t, unique));
                else
                    projectPanel->refresh();
            });
    connect(p, &ProjectPanel::entryTextureRequested, this,
            [this](const TextureProjectPtr& t) {
                documentStack->push(new SetEntryTextureCommand(document, t->textureId));
            });
    // Shared shader libraries (spec §B3.4): edited in the Shader Editor.
    auto openLibrary = [this](const QString& name) {
        if (!document || !document->shaderLibrary(name))
            return;
        clearShaderPreview();
        shaderEditor->showLibrary(name);
        layouts->switchTo("shader");
        shaderEditorDock->toggleView(true);
        shaderEditorDock->setAsCurrentTab();
        shaderEditor->focusCode();
    };
    connect(p, &ProjectPanel::shaderLibraryActivated, this, openLibrary);
    connect(p, &ProjectPanel::newShaderLibraryRequested, this, [this, openLibrary]() {
        ShaderLibrary lib;
        lib.name = document->uniqueLibraryName(QStringLiteral("library"));
        lib.code = QStringLiteral(
            "// Functions any shader can use: tick this library under Includes\n"
            "// in its Interface panel. Shader parameters and inputs aren't\n"
            "// visible here; pass what a function needs as arguments.\n"
            "\n"
            "float remap(float value, float lo, float hi)\n"
            "{\n"
            "    return clamp((value - lo) / (hi - lo), 0.0, 1.0);\n"
            "}\n");
        documentStack->push(
            new AddShaderLibraryCommand(document, int(document->shaderLibraries.size()), lib));
        openLibrary(lib.name);
    });
    connect(p, &ProjectPanel::renameShaderLibraryRequested, this,
            [this](const QString& from, const QString& to) {
                documentStack->push(new RenameShaderLibraryCommand(document, from, to));
            });
    connect(p, &ProjectPanel::deleteShaderLibraryRequested, this, [this](const QString& name) {
        documentStack->push(new RemoveShaderLibraryCommand(document, name));
    });
    connect(p, &ProjectPanel::importImagesRequested, this, &MainWindow::importImages);
    connect(p, &ProjectPanel::renameImageRequested, this,
            [this](const QString& id, const QString& name) {
                documentStack->push(new RenameAssetCommand(document, id, name));
            });
    connect(p, &ProjectPanel::replaceImageRequested, this, &MainWindow::replaceImage);
    connect(p, &ProjectPanel::useInSceneRequested, this, [this](const QString& id) {
        if (!document || !document->activeScene)
            return;
        const auto scene = document->activeScene;
        PresentationScene after = *scene;
        const bool model = AssetStore::instance().info(id).kind == QLatin1String("model");
        if (model && !after.objects.isEmpty())
            after.objects.first().mesh = AssetStore::refForId(id);
        else if (model)
            return;
        else
            after.environment = AssetStore::refForId(id);
        if (after != *scene)
            documentStack->push(new SceneEditCommand(document, scene, *scene, after,
                                                     model ? "Show Model" : "Use Environment",
                                                     QString()));
    });
    connect(p, &ProjectPanel::deleteImagesRequested, this, &MainWindow::deleteImages);
    connect(p, &ProjectPanel::removeUnusedRequested, this,
            &MainWindow::removeUnusedImages);
    connect(p, &ProjectPanel::exportImageRequested, this, &MainWindow::exportImage);
    connect(p, &ProjectPanel::revealUsagesRequested, this, [this](const QString& id) {
        QStringList lines;
        for (const auto& site : document->findAssetRefs(id))
            if (site.kind != AssetRefSite::SavedValue) // a variable's saved copy
                lines << describeAssetSite(*document, site);
        lines.removeDuplicates();
        QMessageBox::information(
            this, "Usages",
            lines.isEmpty()
                ? QString("\"%1\" isn't used anywhere.").arg(document->assetName(id))
                : QString("\"%1\" is used in:\n\n%2")
                      .arg(document->assetName(id), lines.join("\n")));
    });
}

void MainWindow::updateTextureThumbnail()
{
    if (!project || !renderer || !renderer->isRenderComplete())
        return;
    // The texture's first channel (spec §A5 thumbnails): albedo if it has
    // one, else whichever is assigned first.
    ChannelRef ref = project->textureChannels.value(TextureChannel::Albedo);
    if (ref.isEmpty() && !project->textureChannels.isEmpty())
        ref = project->textureChannels.first();
    auto node = project->nodes.value(ref.node);
    if (!node || !renderer->nodeTexture(node, ref.port))
        return;
    const QImage image = renderer->readNodeImage(node, ref.port);
    if (!image.isNull())
        projectPanel->setTextureThumbnail(
            project, image.scaled(64, 64, Qt::KeepAspectRatio, Qt::SmoothTransformation));
}

void MainWindow::addNewTexture()
{
    if (!document)
        return;
    graphWidget->syncPositionsToModel();
    auto texture = TextureProject::createEmpty();
    texture->name = document->uniqueTextureName("Texture");
    // New textures start at the size the user is working at.
    if (project) {
        texture->textureWidth = project->textureWidth;
        texture->textureHeight = project->textureHeight;
    }
    texture->filePath = document->filePath;
    const int index = project ? int(document->textures.indexOf(project)) + 1
                              : int(document->textures.size());
    documentStack->push(new AddTextureCommand(document, texture, index));
    projectDock->toggleView(true);
    projectDock->raise();
    projectPanel->editTextureName(texture);
}

void MainWindow::duplicateTexture(const TextureProjectPtr& texture)
{
    if (!document || !texture)
        return;
    if (texture == project)
        graphWidget->syncPositionsToModel();
    // The saved form is a complete copy: nodes, variables, presets, nodes
    // this build can't load. Node ids stay as they are; they're only unique
    // within a texture.
    TextureProjectPtr copy;
    if (texture->isShader()) {
        const auto& data = *texture->shader;
        copy = Project::createShaderTexture(data.invalidDefinitionJson.isEmpty()
                                                ? data.definition.toJson()
                                                : data.invalidDefinitionJson,
                                            data.code);
    }
    else {
        const auto doc = document;
        copy = Project::loadTextureFromJson(
            Project::saveTextureJson(texture), nullptr,
            [doc](const QString& id) { return doc->textureById(id); });
    }
    copy->name = document->uniqueTextureName(texture->name + " Copy");
    copy->filePath = document->filePath;
    copy->packageEntry = texture->packageEntry;
    const int index = int(document->textures.indexOf(texture)) + 1;
    documentStack->push(
        new AddTextureCommand(document, copy, index, "Duplicate Texture"));
}

void MainWindow::deleteTexture(const TextureProjectPtr& texture)
{
    if (!document || !texture)
        return;
    if (!texture->isShader() && document->graphTextureCount() < 2)
        return; // a document keeps one graph
    // Undoable (Ctrl+Z in the Project panel), so no confirmation, unless
    // nodes use the texture (a shader, or a graph used as a node): they
    // stay, marked missing, until an undo brings it back.
    const auto uses = document->textureInstances(texture->textureId);
    if (!uses.isEmpty()) {
        QStringList lines;
        for (const auto& [graph, node] : uses)
            lines << QString::fromUtf8("%1 › %2").arg(graph->name, node->title);
        lines.removeDuplicates();
        const auto answer = QMessageBox::question(
            dialogParent(), texture->isShader() ? "Delete Shader" : "Delete Texture",
            QString("\"%1\" is used by:\n\n%2\n\nThose nodes will show it as "
                    "missing. Delete it anyway?")
                .arg(texture->name, lines.join("\n")),
            QMessageBox::Yes | QMessageBox::Cancel, QMessageBox::Cancel);
        if (answer != QMessageBox::Yes)
            return;
    }
    documentStack->push(new RemoveTextureCommand(document, texture));
}

namespace {
// "Image", "Model" or "Environment": what the assets are, for messages.
QString assetNoun(const QStringList& ids)
{
    QString kind;
    for (const auto& id : ids) {
        const QString k = AssetStore::instance().info(id).kind;
        if (!kind.isEmpty() && k != kind)
            return QStringLiteral("Asset");
        kind = k;
    }
    if (kind == QLatin1String("model"))
        return QStringLiteral("Model");
    if (kind == QLatin1String("environment"))
        return QStringLiteral("Environment");
    return QStringLiteral("Image");
}
} // namespace

void MainWindow::importImages(const QStringList& requested)
{
    if (!document)
        return;
    QStringList paths = requested;
    if (paths.isEmpty()) {
        paths = QFileDialog::getOpenFileNames(
            this, "Import", QString(),
            "Images, Models and Environments (*.png *.jpg *.jpeg *.webp *.tga *.tif *.tiff "
            "*.bmp *.glb *.hdr);;Images (*.png *.jpg *.jpeg *.webp *.tga *.tif *.tiff *.bmp);;"
            "Models (*.glb);;Environments (*.hdr);;All Files (*)");
        if (paths.isEmpty())
            return;
    }
    QList<QPair<QString, QString>> assets;
    QStringList failures;
    for (const QString& path : paths) {
        QString error;
        const QString id = AssetStore::instance().addFile(path, &error);
        if (id.isEmpty())
            failures << QString("%1: %2").arg(QFileInfo(path).fileName(), error);
        else
            assets.append({id, QFileInfo(path).fileName()});
    }
    if (!assets.isEmpty())
        documentStack->push(new ImportAssetsCommand(document, assets));
    if (!failures.isEmpty())
        QMessageBox::warning(this, "Import",
                             "These files couldn't be imported:\n\n" + failures.join("\n"));
}

void MainWindow::replaceImage(const QString& assetId)
{
    if (!document)
        return;
    const QString kind = AssetStore::instance().info(assetId).kind;
    const QString filter = kind == QLatin1String("model")         ? "Models (*.glb)"
                           : kind == QLatin1String("environment") ? "Environments (*.hdr)"
                                                                  : "Images (*.png *.jpg *.jpeg *.webp *.tga *.tif *.tiff *.bmp)";
    const QString path = QFileDialog::getOpenFileName(
        this, QString("Replace \"%1\"").arg(document->assetName(assetId)), QString(),
        filter + ";;All Files (*)");
    if (path.isEmpty())
        return;
    QString error;
    QString newId = AssetStore::instance().addFile(path, &error);
    if (!newId.isEmpty() && AssetStore::instance().info(newId).kind != kind) {
        newId.clear();
        error = QStringLiteral("it isn't the same kind of file");
    }
    if (newId.isEmpty()) {
        QMessageBox::warning(this, "Replace " + assetNoun({assetId}),
                             QString("%1 couldn't be read: %2")
                                 .arg(QFileInfo(path).fileName(), error));
        return;
    }
    if (newId == assetId)
        return; // the same image
    documentStack->push(
        new ReplaceAssetCommand(document, assetId, newId, QFileInfo(path).fileName()));
}

void MainWindow::deleteImages(const QStringList& assetIds)
{
    if (!document || assetIds.isEmpty())
        return;
    // In use: say where, and offer to clear those uses (spec §A8).
    QStringList where;
    for (const auto& id : assetIds)
        for (const auto& site : document->findAssetRefs(id))
            if (site.kind != AssetRefSite::SavedValue)
                where << describeAssetSite(*document, site);
    where.removeDuplicates();
    if (!where.isEmpty()) {
        const QString noun = assetNoun(assetIds);
        QMessageBox box(QMessageBox::Warning, "Delete " + noun,
                        QString("%1 in use:\n\n%2\n\nDeleting clears these uses.")
                            .arg(assetIds.size() == 1 ? "This " + noun.toLower() + " is"
                                                      : "These " + noun.toLower() + "s are",
                                 where.join("\n")),
                        QMessageBox::Cancel, this);
        auto* del = box.addButton("Delete and Clear Uses", QMessageBox::DestructiveRole);
        box.setDefaultButton(QMessageBox::Cancel);
        box.exec();
        if (box.clickedButton() != del)
            return;
    }
    documentStack->push(new RemoveAssetsCommand(
        document, assetIds,
        assetIds.size() == 1 ? "Delete " + assetNoun(assetIds) : "Delete " + assetNoun(assetIds) + "s"));
}

void MainWindow::removeUnusedImages()
{
    if (!document)
        return;
    const QSet<QString> used = document->usedAssetIds();
    QStringList unused;
    for (const auto& id : document->assetIds())
        if (!used.contains(id))
            unused << id;
    if (!unused.isEmpty())
        documentStack->push(
            new RemoveAssetsCommand(document, unused, "Remove Unused Images"));
}

void MainWindow::exportImage(const QString& assetId)
{
    AssetStore& store = AssetStore::instance();
    if (!document || !store.contains(assetId))
        return;
    const QString ext = AssetStore::extensionForMime(store.info(assetId).mime);
    QString name = document->assetName(assetId);
    if (QFileInfo(name).suffix().isEmpty())
        name += "." + ext;
    const QString path = QFileDialog::getSaveFileName(this, "Export Image", name,
                                                      QString("*.%1").arg(ext));
    if (path.isEmpty())
        return;
    // The bytes exactly as stored: no re-encode.
    QSaveFile file(path);
    if (!file.open(QIODevice::WriteOnly) || file.write(store.bytes(assetId)) < 0 ||
        !file.commit())
        QMessageBox::warning(this, "Export Image",
                             QString("Could not write:\n%1\n\n%2").arg(path, file.errorString()));
}

void MainWindow::applySceneToViewer()
{
    if (!document || !document->activeScene)
        return;
    const PresentationScene& scene = *document->activeScene;
    auto* viewer = view3DWidget->viewer;

    viewer->setViewSettings(scene.view);
    const QString envAsset = AssetStore::idFromRef(scene.environment);
    if (!envAsset.isEmpty() && AssetStore::instance().contains(envAsset)) {
        // An embedded HDR (spec §A10 phase 5).
        viewer->loadEnvironment(scene.environment, scene.environmentRotation,
                                AssetStore::instance().bytes(envAsset));
    }
    else {
        const auto* env = PresentationScene::findEnvironment(scene.environment);
        if (!env)
            env = PresentationScene::findEnvironment(PresentationScene().environment);
        if (env)
            viewer->loadEnvironment(env->resourcePath, scene.environmentRotation);
    }
    QList<ViewObject> objects;
    for (const auto& o : scene.objects) {
        ViewObject v;
        if (const auto* mesh = PresentationScene::findMesh(o.mesh)) {
            v.modelType = mesh->modelType;
        }
        else { // an embedded model (spec §A10 phase 5)
            v.modelType = o.mesh;
            v.data = AssetStore::instance().model(AssetStore::idFromRef(o.mesh));
        }
        v.transform = o.matrix();
        v.tiling = o.tiling;
        v.heightScale = o.heightScale;
        v.visible = o.visible;
        v.castShadows = o.castShadows;
        v.receiveShadows = o.receiveShadows;
        objects.append(v);
    }
    viewer->setObjects(objects);

    QList<ViewLight> lights;
    viewLightIds.clear();
    for (const auto& l : scene.lights) {
        if (!l.visible)
            continue;
        viewLightIds << l.id;
        ViewLight v;
        switch (l.type) {
        case SceneLight::Type::Point:
            v.type = ViewLight::Type::Point;
            break;
        case SceneLight::Type::Spot:
            v.type = ViewLight::Type::Spot;
            break;
        default:
            v.type = ViewLight::Type::Directional;
            break;
        }
        v.direction = l.aimDirection();
        v.position = l.position;
        v.color = l.color;
        v.intensity = l.intensity;
        v.range = l.range;
        v.innerAngle = l.innerAngle;
        v.outerAngle = l.outerAngle;
        v.shadow.enabled = l.castsShadow();
        v.shadow.resolution = l.shadow.resolution;
        v.shadow.softness = l.shadow.softness;
        v.shadow.bias = l.shadow.bias;
        lights.append(v);
    }
    viewer->setLights(lights);
    viewer->setSelectedLight(viewLightIds.indexOf(selectedLightId));

    ViewFloor floor;
    floor.enabled = scene.hasFloor && scene.floor.visible;
    floor.height = scene.floorHeight();
    floor.size = scene.floor.size;
    floor.opacity = scene.floor.opacity;
    viewer->setFloor(floor);

    // Set quietly: the camera signal is for the user moving it.
    {
        QSignalBlocker block(viewer);
        const SceneCamera& camera = scene.camera();
        viewer->setCamera({camera.yaw, camera.pitch, camera.distance, camera.target, camera.fov});
    }
    viewer->setCameraLocked(scene.camera().locked);
    view3DWidget->captureSupersampling = scene.supersampling;
    viewer->setFrameGuide(scene.render.frameGuide && scene.render.height > 0
                              ? float(scene.render.width) / scene.render.height
                              : 0.0f);

    passTextureChannelsToViewer3D();
    view3DWidget->reRender();
}

void MainWindow::editSceneLight(const QString& id, const QString& text,
                                const QString& mergeKey,
                                const std::function<void(SceneLight&)>& change)
{
    if (!document || !document->activeScene)
        return;
    const auto scene = document->activeScene;
    PresentationScene after = *scene;
    for (auto& l : after.lights)
        if (l.id == id)
            change(l);
    if (after == *scene)
        return;
    documentStack->push(new SceneEditCommand(document, scene, *scene, after, text,
                                             mergeKey.isEmpty() ? QString()
                                                                : scene->id + mergeKey));
}

void MainWindow::placeSelectedLight(const QVector3D& point, const QVector3D& normal, bool above)
{
    if (!document || !document->activeScene || selectedLightId.isEmpty()) {
        statusBar()->showMessage("Select a light first, then Shift+click (or Alt+click) where it should go.", 4000);
        return;
    }
    const QVector3D eye = view3DWidget->viewer->cameraPosition();
    editSceneLight(selectedLightId, above ? "Place Light" : "Aim Light", QString(),
                   [&](SceneLight& l) {
                       if (above && l.type != SceneLight::Type::Directional) {
                           // Just above the surface, a little off it.
                           const float lift = l.type == SceneLight::Type::Point ? 1.0f : 3.0f;
                           l.position = point + normal * lift;
                           if (l.type == SceneLight::Type::Spot)
                               l.target = point;
                           return;
                       }
                       switch (l.type) {
                       case SceneLight::Type::Directional: {
                           // Aimed so its highlight lands on the point, seen
                           // from here: the view ray mirrored in the surface.
                           const QVector3D view = (point - eye).normalized();
                           const QVector3D reflected =
                               view - 2.0f * QVector3D::dotProduct(view, normal) * normal;
                           l.direction = -reflected.normalized();
                           if (l.direction.y() > -0.05f) // never from below the horizon
                               l.direction.setY(-0.05f);
                           l.direction.normalize();
                           break;
                       }
                       case SceneLight::Type::Spot:
                           l.target = point;
                           break;
                       case SceneLight::Type::Point:
                           // A point has no aim: Alt+click moves it above.
                           l.position = point + normal * 1.0f;
                           break;
                       }
                   });
}

void MainWindow::arrangeShaderLayout()
{
    // Centre: the Shader Editor (code, problems, interface) over the graph.
    // Left: the 2D view over the 3D view (already there). Right: Properties.
    auto dock = [this](const QString& title) { return dockManager->findDockWidget(title); };
    for (const QString& title : {"Library", "Variables", "Project", "Scene", "Render"})
        if (auto* d = dock(title))
            d->toggleView(false);

    auto* graphDock = dock("Graph");
    auto* centre = graphDock->dockAreaWidget();
    shaderEditorDock->toggleView(true);
    dockManager->addDockWidgetTabToArea(shaderEditorDock, centre);
    dockManager->addDockWidget(ads::BottomDockWidgetArea, graphDock, centre);

    for (auto* d : {graphDock, shaderEditorDock, propertiesDock})
        d->toggleView(true);
    // The editor over the graph. The columns keep the Graph layout's widths.
    setWidgetRatiosInArea(centre, {0.6f, 0.4f});
}

void MainWindow::openShader(const TextureProjectPtr& shader, QString nodeId,
                            bool switchLayout)
{
    if (!shader || !shader->isShader() || !document)
        return;
    // The context: the node asked for, else the first one using the shader
    // in the texture being edited.
    if (nodeId.isEmpty() && project)
        for (const auto& [texture, node] : document->textureInstances(shader->textureId))
            if (texture == project) {
                nodeId = node->id;
                break;
            }
    shaderEditor->showShader(shader, project, nodeId);
    // No node here uses it: show it on its own, fed by its preview inputs.
    if (nodeId.isEmpty())
        showShaderPreview(shader);
    else
        clearShaderPreview();
    if (renderer)
        renderer->compileShader(shader); // the first time it's shown
    showShaderProblems(shader->textureId);

    if (switchLayout) {
        layouts->switchTo("shader");
        shaderEditorDock->toggleView(true);
        shaderEditorDock->setAsCurrentTab();
        shaderEditor->focusCode();
        // The compact graph keeps the context node in view (spec §B4.2),
        // once the layout has given it its new size.
        if (!nodeId.isEmpty())
            QTimer::singleShot(0, this, [this, nodeId]() { graphWidget->centerOnNode(nodeId); });
    }
}

void MainWindow::showShaderPreview(const TextureProjectPtr& shader)
{
    if (!shader || !document)
        return;
    Library* library = project ? project->library : nullptr;
    if (!library && document->entryTexture())
        library = document->entryTexture()->library;
    const int resolution = project ? std::min(project->textureWidth, 1024) : 512;
    auto preview = shaderpreview::build(shader, library, resolution);
    if (!preview.graph)
        return;
    if (!previewRenderer) {
        previewRenderer = new TextureRenderer();
        view2DWidget->followRenderer(previewRenderer);
        connect(previewRenderer, &TextureRenderer::graphicsReset, this,
                &MainWindow::onGraphicsReset);
    }
    previewShader = shader;
    shaderPreview = preview;
    previewRenderer->setProject(preview.graph);
    previewRenderer->compileShader(shader);
    previewRenderer->update();
    view2DWidget->setSelectedNode(preview.node);
}

void MainWindow::onGraphicsReset(const QString& nodeId)
{
    // Every renderer shares the context group, so they all report it; one
    // notice is enough.
    static bool shown = false;
    statusLabel->setText(QStringLiteral("Rendering stopped: the graphics driver reset"));
    if (shown)
        return;
    shown = true;

    QString what;
    if (document) {
        for (const auto& texture : document->textures) {
            const auto node = texture->getNodeById(nodeId);
            if (node) {
                what = QStringLiteral("\u201c%1\u201d in %2").arg(node->title, texture->name);
                break;
            }
        }
    }
    if (what.isEmpty() && shaderPreview.node && shaderPreview.node->id == nodeId && previewShader)
        what = QStringLiteral("the preview of \u201c%1\u201d").arg(previewShader->name);

    auto* box = new QMessageBox(QMessageBox::Warning, QStringLiteral("Graphics Driver Reset"),
                                QStringLiteral("The graphics driver reset while TextureLab was rendering."),
                                QMessageBox::Ok, this);
    box->setInformativeText(
        (what.isEmpty() ? QString()
                        : QStringLiteral("The last node rendered was %1. ").arg(what)) +
        QStringLiteral("Rendering has stopped so nothing else is lost. Save your work and "
                       "restart TextureLab. If that node runs custom shader code, look for "
                       "a loop that never ends."));
    box->setAttribute(Qt::WA_DeleteOnClose);
    box->open();
}

void MainWindow::clearShaderPreview()
{
    if (!previewShader)
        return;
    if (view2DWidget->selectedNode() == shaderPreview.node)
        view2DWidget->clearSelection();
    previewShader.reset();
    shaderPreview = {};
    if (previewRenderer) {
        // Frees the preview graph's textures.
        previewRenderer->setProject(TextureProjectPtr());
        previewRenderer->update();
    }
}

void MainWindow::compilePendingShaders()
{
    const auto pending = std::exchange(pendingShaderCompiles, {});
    // The standalone preview follows its shader: a new interface rebuilds its
    // graph (inputs and preview sources), new code recompiles it.
    if (previewShader && pending.contains(previewShader)) {
        if (!document || !document->textures.contains(previewShader))
            clearShaderPreview();
        else if (pending.value(previewShader))
            showShaderPreview(previewShader);
        else if (previewRenderer && shaderPreview.graph) {
            previewRenderer->compileShader(previewShader);
            shaderPreview.graph->markNodeAsDirty(shaderPreview.node);
            previewRenderer->update();
        }
    }
    if (!renderer || !document)
        return;
    for (auto it = pending.begin(); it != pending.end(); ++it) {
        const auto& shader = it.key();
        if (!document->textures.contains(shader))
            continue;
        renderer->compileShader(shader);
        if (it.value()) {
            graphWidget->syncShaderNodes(shader->textureId,
                                         !renderer->shaderCompiledOk(shader->textureId));
            // Properties may show one of its nodes.
            propWidget->refreshFromModel();
        }
    }
    renderer->update();
    view2DWidget->reRenderNode();
    view3DWidget->reRender();
}

void MainWindow::showShaderProblems(const QString& shaderId)
{
    auto shader = shaderEditor->shader();
    if (!shader || shader->textureId != shaderId || !renderer)
        return;
    const auto problems = renderer->shaderProblems(shaderId);
    shaderEditor->setProblems(problems);
}

void MainWindow::arrangePresentationLayout()
{
    // Centre: the 3D view. Left: Scene over Project. Right: Properties.
    // The graph, 2D view, Library and Variables are closed (Window ›
    // Panels brings them back).
    auto dock = [this](const QString& title) { return dockManager->findDockWidget(title); };
    for (const QString& title : {"Graph", "2D View", "Library", "Variables",
                                 "Shader Editor"})
        if (auto* d = dock(title))
            d->toggleView(false);

    auto* view3d = dock("3D View");
    auto* centre = dockManager->addDockWidget(ads::CenterDockWidgetArea, view3d);
    auto* left = dockManager->addDockWidget(ads::LeftDockWidgetArea, sceneDock, centre);
    dockManager->addDockWidget(ads::BottomDockWidgetArea, projectDock, left);
    auto* right = dockManager->addDockWidget(ads::RightDockWidgetArea, propertiesDock, centre);
    dockManager->addDockWidget(ads::BottomDockWidgetArea, renderDock, right);
    for (auto* d : {view3d, sceneDock, projectDock, propertiesDock, renderDock})
        d->toggleView(true);
    setWidgetRatiosInArea(centre, {1.0f / 5, 3.0f / 5, 1.0f / 5});
    Q_UNUSED(right);
}
