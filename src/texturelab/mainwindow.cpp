#include "mainwindow.h"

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
#include <QLayout>
#include <QList>
#include <QMenu>
#include <QMenuBar>
#include <QMessageBox>
#include <QMimeData>
#include <QOpenGLContext>
#include <QOpenGLFunctions>
#include <QProgressBar>
#include <QPushButton>
#include <QEventLoop>
#include <QProgressDialog>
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
#include "widgets/librarywidget.h"
#include "widgets/properties/propertieswidget.h"
#include "widgets/view2dwidget.h"
#include "widgets/view3dwidget.h"

#include "viewer3d.h"

#include "libraries/libraryversionmigrator.h"
#include "libraries/libversion.h"
#include "models.h"
#include "project.h"
#include "package/tlab.h"
#include "props.h"

#include "graph/scene.h"
#include "graphics/texturerenderer.h"

MainWindow::MainWindow(QWidget* parent) : QMainWindow(parent)
{
    resize(1280, 720);
    setAcceptDrops(true);
    qApp->installEventFilter(this); // for QEvent::Quit, see eventFilter()

    undoStack = new QUndoStack(this);
    connect(undoStack, &QUndoStack::cleanChanged, this,
            &MainWindow::onCleanChanged);

    // Any command (or its undo) can add, remove or re-point the node a
    // texture channel maps to — deleting an assigned node being the obvious
    // one. Re-sync the viewer and the graph's channel labels from the model
    // after every stack move so they can't drift, and kick the render loop in
    // case the command marked nodes dirty without rendering them.
    connect(undoStack, &QUndoStack::indexChanged, this, [this](int) {
        if (!this->project)
            return;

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

    // Editing layouts. Only Graph (today's arrangement) for now; Shader and
    // Presentation layouts register here as they land (spec §B4.2, §C5).
    layouts = new LayoutManager(dockManager, this);
    layouts->addLayout("graph", "Graph");
    toolBar->insertWidget(exportButtonAction, layouts->createSwitcher(toolBar));

    // After the docks: the Edit menu reuses the graph's clipboard actions.
    this->setupMenus();

    // setup callbacks for the widgets that are created once
    connect(this->graphWidget, &GraphWidget::nodeSelectionChanged,
            [this](const TextureNodePtr& node) {
                if (!!node) {
                    this->propWidget->setSelectedNode(node);
                    // this->view2DWidget->setSelectedNode(node);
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

    connect(
        this->propWidget, &PropertiesWidget::textureChannelUpdated,
        [this](const TextureChannel& name, const TextureNodePtr& node) {
            if (!this->project)
                return;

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
                    if (this->project->textureChannels[ch] == node->id) {
                        QString oldNodeId = node->id;
                        // Apply immediately, then push command (first-redo
                        // no-op)
                        this->project->textureChannels.remove(ch);
                        syncViewer();
                        if (undoStack)
                            undoStack->push(new TextureChannelAssignCommand(
                                this->project, ch, oldNodeId, "", syncViewer));
                        break;
                    }
                }
            }
            else {
                QString oldNodeId =
                    this->project->textureChannels.value(name, "");
                // Apply immediately, then push command (first-redo no-op)
                this->project->textureChannels[name] = node->id;
                syncViewer();
                if (undoStack)
                    undoStack->push(new TextureChannelAssignCommand(
                        this->project, name, oldNodeId, node->id, syncViewer));
            }
        });

    // set default empty project
    auto project = TextureProject::createEmpty();
    this->setProject(project);

    // GPU details go to Sentry from TextureRenderer::setup(), where a
    // context is guaranteed current (see SystemInfo::reportGpuContext()).

    // test texture rendering
    //     auto renderer = new TextureRenderer();
    //     renderer->testRendering();
}

void MainWindow::passTextureChannelsToViewer3D()
{
    auto viewer = this->view3DWidget->viewer;
    viewer->clearTextures();

    for (auto channel : this->project->textureChannels.keys()) {
        auto nodeId = this->project->textureChannels[channel];

        auto node = this->project->getNodeById(nodeId);
        if (!node)
            continue;

        // Skip nodes whose FBO/shader aren't ready yet: textureId() would
        // otherwise dereference a null texture. They'll be picked up on the
        // next sync once the render worker has produced their texture.
        if (!node->isGraphicsResourcesInitialized())
            continue;

        switch (channel) {
        case TextureChannel::Albedo:
            viewer->setAlbedoTexture(node->textureId());
            break;
        case TextureChannel::Normal:
            viewer->setNormalTexture(node->textureId());
            break;
        case TextureChannel::Metalness:
            viewer->setMetalnessTexture(node->textureId());
            break;
        case TextureChannel::Roughness:
            viewer->setRoughnessTexture(node->textureId());
            break;
        case TextureChannel::Height:
            viewer->setHeightTexture(node->textureId());
            break;
        case TextureChannel::AO:
            viewer->setAoTexture(node->textureId());
            break;
        case TextureChannel::Alpha:
            viewer->setAlphaTexture(node->textureId());
            break;
        default:
            break;
        }
    }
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
        auto nodeId = project->textureChannels[ch];
        auto sceneNode = graphWidget->scene->nodes.value(nodeId);
        if (sceneNode)
            sceneNode->setChannel(channelName(ch));
    }
}

void MainWindow::setProject(TextureProjectPtr project)
{
    catalogTextureId = -1;

    // Clear widget state from the old project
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

    this->project = project;
    this->syncedChannels = project->textureChannels;

    // Tagged rather than only breadcrumbed so a crash event carries the graph
    // size and resolution it happened at, which is what the GTX 750 / 4K report
    // was missing.
    Telemetry::setTag("project.node_count",
                      std::to_string(project->nodes.size()));
    Telemetry::setTag("texture.resolution",
                      std::to_string(project->textureWidth));

    this->graphWidget->setTextureProject(project);
    this->syncChannelLabelsToScene();
    this->libraryWidget->setLibrary(project->library);
    this->libraryWidget->setLibraryVersion(
        project->libraryVersion,
        project->libraryVersion == libVersionToString(currentLibVersion()));

    this->propWidget->clearSelection();
    this->propWidget->setProject(project);
    this->propWidget->setScene(this->graphWidget->scene);
    this->variablesWidget->setProject(project);

    renderer = new TextureRenderer();
    renderer->setProject(project);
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
            [this](const QString& nodeId, GLuint texId, const QPixmap&) {
                if (!this->project)
                    return;

                auto viewer = this->view3DWidget->viewer;
                for (auto channel : this->project->textureChannels.keys()) {
                    if (this->project->textureChannels[channel] == nodeId) {
                        switch (channel) {
                        case TextureChannel::Albedo:
                            viewer->setAlbedoTexture(texId);
                            break;
                        case TextureChannel::Normal:
                            viewer->setNormalTexture(texId);
                            break;
                        case TextureChannel::Metalness:
                            viewer->setMetalnessTexture(texId);
                            break;
                        case TextureChannel::Roughness:
                            viewer->setRoughnessTexture(texId);
                            break;
                        case TextureChannel::Height:
                            viewer->setHeightTexture(texId);
                            break;
                        case TextureChannel::AO:
                            viewer->setAoTexture(texId);
                            break;
                        case TextureChannel::Alpha:
                            viewer->setAlphaTexture(texId);
                            break;
                        default:
                            break;
                        }
                        this->view3DWidget->reRender();
                        break;
                    }
                }
            });

    renderer->update();

    setWindowTitle(project->name + " - TextureLab");
    undoStack->clear();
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
    auto undoAction = undoStack->createUndoAction(this, tr("Undo"));
    undoAction->setShortcut(QKeySequence::Undo);
    editMenu->addAction(undoAction);
    auto redoAction = undoStack->createRedoAction(this, tr("Redo"));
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
    undoAction->setEnabled(undoStack->canUndo());
    connect(undoAction, &QAction::triggered, this, [this]() {
        undoStack->undo();
        refreshAfterUndo();
    });
    connect(undoStack, &QUndoStack::canUndoChanged, undoAction,
            &QAction::setEnabled);
    toolBar->addAction(undoAction);

    auto redoAction = new QAction(themedToolIcon(":/icons/redo.svg"), "Redo", this);
    redoAction->setEnabled(undoStack->canRedo());
    connect(redoAction, &QAction::triggered, this, [this]() {
        undoStack->redo();
        refreshAfterUndo();
    });
    connect(undoStack, &QUndoStack::canRedoChanged, redoAction,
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

    auto exportMenu = new QMenu(this);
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
    addDock("Library", ads::BottomDockWidgetArea, this->libraryWidget,
            rightArea);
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
    const QImage frame = viewer->grabFramebuffer();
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
    auto project = Project::loadTexture(":examples/" + name + ".texture");
    if (!project)
        return false;
    project->name = name;
    setProject(project);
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
    auto json = read.graph;

    // A file from a newer TextureLab would otherwise be read as the current
    // library version, its unknown nodes dropped, and re-saved as such.
    auto versionStr = json["libraryVersion"].toString();
    if (!versionStr.isEmpty() && !isKnownLibVersionString(versionStr)) {
        QMessageBox::warning(
            dialogParent(), "Open Texture",
            QString("This texture uses library version \"%1\", which is "
                    "newer than this version of TextureLab supports.\n\n"
                    "Update TextureLab to open it.")
                .arg(versionStr));
        return;
    }

    LibraryVersionMigrator migrator(json);
    if (migrator.needsMigration()) {
        QStringList chain;
        chain << libVersionToString(migrator.sourceVersion());
        for (auto v : migrator.versionsCrossed())
            chain << libVersionToString(v);

        auto choice = QMessageBox::question(
            dialogParent(), "Upgrade Texture?",
            QString("This texture was created with library version %1.\n\n"
                    "Upgrade it to %2 (%3) to use the latest nodes and "
                    "improvements?%4")
                .arg(libVersionToString(migrator.sourceVersion()),
                     libVersionToString(migrator.targetVersion()),
                     chain.join(" → "),
                     lookChangeNote(migrator)),
            QMessageBox::Yes | QMessageBox::No, QMessageBox::Yes);

        if (choice == QMessageBox::Yes)
            json = migrator.migrate();
    }

    QStringList skippedTypes;
    auto project = Project::loadTextureFromJson(json, &skippedTypes);

    QFileInfo fileInfo(filePath);
    project->name = read.name.isEmpty() ? fileInfo.completeBaseName() : read.name;
    project->filePath = filePath;
    project->package = read.package;

    // Deliberately no file name or path: the consent prompt promises counts and
    // settings, not what the user is working on.
    Telemetry::breadcrumb("project", "opened",
                          {{"node_count", (int64_t)project->nodes.size()},
                           {"resolution", (int64_t)project->textureWidth},
                           {"library_version",
                            project->libraryVersion.toStdString()}});
    setProject(project);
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

    auto newProject = Project::loadTextureFromJson(migrator.migrate());
    newProject->name = this->project->name;
    newProject->filePath = this->project->filePath;
    newProject->package = this->project->package;

    const qint64 textureId = catalogTextureId; // same file, same catalog row
    setProject(newProject);
    catalogTextureId = textureId;

    // setProject() clears the undo stack, which leaves it clean; the file on
    // disk is still the old version, so make sure closing prompts to save.
    undoStack->resetClean();
}

void MainWindow::newProject()
{
    if (!promptSaveIfDirty())
        return;
    Telemetry::breadcrumb("project", "new project");
    setProject(TextureProject::createEmpty());
}

void MainWindow::saveProject()
{
    // A legacy .texture (or an example, or a new texture) is saved as a .tlab
    // next to it, never over it (spec §A9).
    if (project->filePath.isEmpty() || !project->package.fromPackage) {
        saveProjectAs();
        return;
    }
    saveProjectTo(project->filePath);
}

void MainWindow::saveProjectAs()
{
    // Suggest the current name as a .tlab, in the current file's folder.
    QString suggestion;
    if (!project->filePath.isEmpty()) {
        const QFileInfo info(project->filePath);
        suggestion = info.absoluteDir().filePath(info.completeBaseName() + ".tlab");
    }
    else if (!project->name.isEmpty()) {
        suggestion = project->name + ".tlab";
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
    // Allowed while the file uses no format features (spec §A4.1); none
    // exist yet, so always.
    QString suggestion = project->name + ".texture";
    if (!project->filePath.isEmpty()) {
        const QFileInfo info(project->filePath);
        suggestion = info.absoluteDir().filePath(info.completeBaseName() + ".texture");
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
    QImage frame = viewer->grabFramebuffer();
    if (frame.isNull())
        return QByteArray();
    frame = frame.scaled(256, 256, Qt::KeepAspectRatio, Qt::SmoothTransformation);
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
                           {"resolution", (int64_t)project->textureWidth}});

    // The name is the file's; set before serializing so the manifest has it.
    const QString previousName = project->name;
    project->name = QFileInfo(filePath).completeBaseName();
    auto written = tlab::write(project, grabPackageThumbnail(),
                               QCoreApplication::applicationVersion());

    // QSaveFile writes to a temp file and renames on commit(), so a failed
    // write (read-only location, full disk) leaves the existing file intact.
    QSaveFile file(filePath);
    if (!written.ok || !file.open(QIODevice::WriteOnly) ||
        file.write(written.bytes) < 0 || !file.commit()) {
        project->name = previousName;
        QMessageBox::warning(this, "Save Texture",
                             QString("Could not save the texture to:\n%1\n\n%2")
                                 .arg(filePath, written.ok ? file.errorString()
                                                           : written.error));
        return false;
    }

    // Only adopt the new path once the write has succeeded.
    project->filePath = filePath;
    tlab::markSaved(project->package, filePath, written);

    undoStack->setClean();
    onCleanChanged(true); // name may have changed while already clean
    addToRecentFiles(project->filePath);
    catalogTextureId =
        CatalogService::instance().recordSaved(project, project->filePath);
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
                [this]() { undoStack->resetClean(); });
    }

    if (this->project) {
        this->exportDialog->setProject(this->project);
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
    if (this->project->exportDestination.isEmpty()) {
        QString dir = QFileDialog::getExistingDirectory(
            this, "Select Export Destination", "",
            QFileDialog::ShowDirsOnly | QFileDialog::DontResolveSymlinks);

        if (dir.isEmpty()) {
            // User cancelled
            return;
        }

        // Save destination to project (saved in the file, so mark dirty)
        this->project->exportDestination = dir;
        undoStack->resetClean();

        // Also update dialog if it exists
        if (this->exportDialog) {
            this->exportDialog->setProject(this->project);
        }
    }

    // Perform export with project settings
    handleExport(this->project->exportDestination,
                 this->project->exportFilePattern);
}

void MainWindow::handleExport(const QString& destination,
                              const QString& pattern)
{
    // The destination path is deliberately not recorded — only the shape of
    // the export.
    Telemetry::breadcrumb("export", "export started",
                          {{"resolution", (int64_t)(this->project
                                                        ? this->project->textureWidth
                                                        : 0)},
                           {"pattern", pattern.toStdString()}});
    if (!this->project || !this->renderer) {
        QMessageBox::warning(this, "Export Error",
                             "No project loaded or renderer not initialized.");
        return;
    }

    // Find all output nodes
    QVector<TextureNodePtr> outputNodes;
    for (auto& node : this->project->nodes) {
        // Check if this is an output node by checking the library name
        if (node->title == "Output") {
            outputNodes.append(node);
        }
    }

    if (outputNodes.isEmpty()) {
        QMessageBox::information(this, "Export",
                                 "No output nodes found in the project.");
        return;
    }

    // Make renderer's context current for reading texture data
    if (!this->renderer->ctx) {
        QMessageBox::warning(this, "Export Error",
                             "Renderer context not initialized.");
        return;
    }

    // Rendering is incremental and asynchronous, so right after an edit (or
    // straight after opening) some outputs still hold stale or partial
    // results. Wait for the graph to settle rather than exporting those.
    if (!this->renderer->isRenderComplete()) {
        QProgressDialog progress("Waiting for the texture to finish rendering...",
                                 "Cancel", 0, 0, this);
        progress.setWindowModality(Qt::WindowModal);
        progress.setMinimumDuration(300);

        QEventLoop loop;
        TextureRenderer* r = this->renderer;
        auto done = connect(r, &TextureRenderer::renderProgress, &loop,
                            [&loop, r](int, int) {
                                if (r->isRenderComplete())
                                    loop.quit();
                            });
        connect(&progress, &QProgressDialog::canceled, &loop, &QEventLoop::quit);
        r->update(); // in case nothing is queued yet
        if (!r->isRenderComplete())
            loop.exec();
        disconnect(done);

        // Cancelled, or the project was swapped out from under us.
        if (this->renderer != r || !r->isRenderComplete()) {
            Telemetry::breadcrumb("export", "export cancelled while rendering");
            return;
        }
    }

    // Store the previous context to restore it later
    QOpenGLContext* previousContext = QOpenGLContext::currentContext();
    QSurface* previousSurface =
        previousContext ? previousContext->surface() : nullptr;

    // Make renderer context current
    this->renderer->ctx->makeCurrent(this->renderer->surface);

    // Create exporter
    Exporter exporter;

    // Export each output node
    int successCount = 0;
    QStringList failures; // "file: reason", shown to the user
    QStringList renamed;  // outputs whose name collided with an earlier one
    QSet<QString> usedNames;

    for (auto& node : outputNodes) {
        // Get the output name from the node's property
        QString outputName = "";
        if (node->hasProp("name")) {
            outputName = node->getProp("name")->getValue().toString();
        }

        // Use node title if name property is empty
        if (outputName.isEmpty()) {
            outputName = "output";
        }

        // Get precision setting (0 = 8-bit, 1 = 16-bit)
        int precision = 0;
        if (node->hasProp("precision")) {
            precision = node->getProp("precision")->getValue().toInt();
        }

        // Get components setting (0=RGBA, 1=RGB, 2=R, 3=G, 4=B, 5=A)
        int components = 0;
        if (node->hasProp("components")) {
            components = node->getProp("components")->getValue().toInt();
        }

        // Generate filename using pattern
        QString baseName = pattern;
        baseName.replace("${project}", this->project->name);
        baseName.replace("${name}", outputName);

        // Two outputs with the same name would silently overwrite each other;
        // number the later ones instead.
        QString uniqueName = baseName;
        for (int n = 2; usedNames.contains(uniqueName.toLower()); ++n)
            uniqueName = QString("%1_%2").arg(baseName).arg(n);
        if (uniqueName != baseName)
            renamed << QString("%1.png → %2.png").arg(baseName, uniqueName);
        usedNames.insert(uniqueName.toLower());

        QString filename = uniqueName + ".png";

        QString fullPath = destination + "/" + filename;

        // Get the texture from the node
        if (!node->texture) {
            failures << QString("%1: not rendered").arg(filename);
            continue;
        }

        // Export using Exporter class
        ExportResult result = exporter.exportTexture(node->texture, fullPath,
                                                     precision, components);

        if (result.success)
            successCount++;
        else
            failures << QString("%1: %2").arg(filename, result.errorMessage);
    }

    // Restore previous context
    if (previousContext && previousSurface) {
        previousContext->makeCurrent(previousSurface);
    }
    else {
        this->renderer->ctx->doneCurrent();
    }

    Telemetry::breadcrumb("export", "export finished",
                          {{"exported", (int64_t)successCount},
                           {"failed", (int64_t)failures.size()},
                           {"renamed", (int64_t)renamed.size()}});

    // Show result message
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

void MainWindow::onCleanChanged(bool clean)
{
    if (!project)
        return;
    QString title = project->name + " - TextureLab";
    setWindowTitle(clean ? title : "*" + title);
}

bool MainWindow::promptSaveIfDirty()
{
    if (undoStack->isClean())
        return true;

    QString name = project ? project->name : "Untitled";
    auto choice = QMessageBox::question(
        dialogParent(), "Unsaved Changes",
        QString("Save changes to \"%1\" before continuing?").arg(name),
        QMessageBox::Save | QMessageBox::Discard | QMessageBox::Cancel);

    if (choice == QMessageBox::Save) {
        saveProject();
        return undoStack->isClean(); // false if save was cancelled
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
    if (this->renderer) {
        delete this->renderer;
        this->renderer = nullptr;
    }
}