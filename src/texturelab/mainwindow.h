#ifndef MAINWINDOW_H
#define MAINWINDOW_H

#include "DockManager.h"
#include "document.h"
#include "shaderpreview.h"
#include "models.h"
#include "scene.h"
#include "viewer3d.h"
#include <QCloseEvent>
#include <QMap>
#include <QDragEnterEvent>
#include <QDropEvent>
#include <QMainWindow>
#include <QMenu>
#include <QSettings>
#include <QSharedPointer>
#include <QString>
#include <QHash>
#include <QUndoGroup>
#include <QUndoStack>

class GraphWidget;
class LibraryWidget;
class PropertiesWidget;
class VariablesWidget;
class View2DWidget;
class View3DWidget;
class TextureRenderer;
class ExportDialog;
class LauncherWindow;
class LayoutManager;
class ProjectPanel;
class ScenePanel;
class ShaderEditorWidget;

class TextureProject;
typedef QSharedPointer<TextureProject> TextureProjectPtr;

class QTimer;
class QToolBar;
class QProgressBar;
class QLabel;
class MainWindow : public QMainWindow {
    Q_OBJECT

public:
    MainWindow(QWidget* parent = nullptr);
    ~MainWindow();

    // Shows the launcher over the editor. Called at startup (before this window
    // is ever shown) and from the Home button in the status bar.
    void showLauncher();

    // Shared by the Open dialog, recent-files menu, and drag-and-drop:
    // prompts to save if dirty, reads the file, offers the
    // version-upgrade dialog if needed, then loads it.
    void openProjectFromPath(const QString& filePath);
    // Loads a bundled example by display name ("Copper"), as the Examples
    // menu does. False if there's no such example or the user cancelled.
    bool openExample(const QString& name);

protected:
    void setupToolbar();
    void setupMenus();
    void setupDocks();
    void closeEvent(QCloseEvent* event) override;
    void showEvent(QShowEvent* event) override;
    // Watches the application for QEvent::Quit (Cmd+Q, session logout) so the
    // launcher lets itself be closed instead of cancelling the quit.
    bool eventFilter(QObject* watched, QEvent* event) override;
    void dragEnterEvent(QDragEnterEvent* event) override;
    void dropEvent(QDropEvent* event) override;

    // menu callbacks
    void openProject();

    void newProject();
    void saveProject();
    void saveProjectAs();
    bool saveProjectTo(const QString& filePath);
    void exportLegacyTexture();
    // The 3D view, small, as PNG: the package's thumbnail.png.
    QByteArray grabPackageThumbnail();
    void showExportDialog();
    void directExport();
    // Exports the active texture's outputs, or every texture's.
    void handleExport(const QString& destination, const QString& pattern,
                      bool allTextures = false);
    void exportAllTextures();

    // The window a modal should belong to right now.
    //
    // Opening a texture from the launcher runs through MainWindow while
    // MainWindow itself is still hidden, and a dialog parented to a hidden
    // widget has nothing to center on — Qt drops it on whichever screen that
    // widget nominally lives on, which on a multi-monitor desk is usually not
    // the one the user is looking at.
    QWidget* dialogParent();

    // Grabs the 3D viewport and stores it as this texture's launcher thumbnail.
    // No-op when the viewport has never initialized its GL context, or when the
    // texture isn't in the index.
    void captureLauncherThumbnail(int source);

    void passTextureChannelsToViewer3D();
    // The texture the active scene's object shows: a fixed one, or the
    // texture being edited.
    TextureProjectPtr sceneTexture() const;
    // The texture a scene object shows: its own, or the one being edited.
    TextureProjectPtr objectTexture(const SceneObject& object) const;
    // The maps the renderer has for an object's channels.
    ViewMaps mapsFor(const SceneObject& object) const;
    // Whether a node of `texture` feeds a channel some object shows (and
    // its height, for the shadows).
    bool feedsSceneObject(const TextureProjectPtr& texture, const QString& nodeId,
                          bool* height = nullptr) const;
    // Pushes the active scene into the 3D view.
    void applySceneToViewer();
    // Viewport light editing (spec §C5.3).
    void editSceneLight(const QString& id, const QString& text, const QString& mergeKey,
                        const std::function<void(SceneLight&)>& change);
    void placeSelectedLight(const QVector3D& point, const QVector3D& normal, bool above);
    // The Presentation layout's default arrangement (spec §C5.1).
    void arrangePresentationLayout();
    // The Shader layout's default arrangement (spec §B4.2): the Shader
    // Editor in the centre, the 2D and 3D views on the left, Properties on
    // the right, the graph below.
    void arrangeShaderLayout();
    // Shows `shader` in the Shader Editor.
    // `nodeId` (in the texture being edited) is the context: the node the 2D
    // view shows; empty picks the first node using the shader, if any.
    // `switchLayout`: go to the Shader layout and focus the code.
    void openShader(const TextureProjectPtr& shader, QString nodeId,
                    bool switchLayout);
    // The shader panels follow a compile of the shader they show.
    void showShaderProblems(const QString& shaderId);
    // Compiles the shaders edited since the last call (see shaderChanged).
    void compilePendingShaders();
    void syncChannelLabelsToScene();

    // Opens `document`: a fresh renderer and undo history, on its entry
    // texture.
    void setDocument(TextureDocumentPtr document);
    // Opens a single texture as a new document.
    void setProject(TextureProjectPtr project);
    // Switches the editor to another texture of the open document. Its
    // renders and undo history are kept (spec §A7.4).
    void setActiveTexture(const TextureProjectPtr& texture);

    void connectProjectPanel();
    // Reads the active texture's first channel back, small, for its Project
    // panel entry. Called once a render completes.
    void updateTextureThumbnail();
    // Project panel actions, as undoable document commands.
    void addNewTexture();
    void duplicateTexture(const TextureProjectPtr& texture);
    void deleteTexture(const TextureProjectPtr& texture);
    void importImages(const QStringList& paths);
    void replaceImage(const QString& assetId);
    void deleteImages(const QStringList& assetIds);
    void removeUnusedImages();
    void exportImage(const QString& assetId);

    // Upgrades the currently open project's library in place, via the
    // Library dock panel's "Upgrade" button.
    void upgradeCurrentProjectLibrary();

    void addToRecentFiles(const QString& filePath);
    void updateRecentFilesMenu();

    void onCleanChanged(bool clean);

    // Returns false if the user cancelled a "save changes?" dialog.
    bool promptSaveIfDirty();

    // Clean when every undo stack (the document's and each texture's) is at
    // its clean state.
    bool isDocumentClean() const;
    // Something not undoable changed (export settings, a library upgrade).
    void markDocumentDirty();
    void markDocumentSaved();
    void updateWindowTitle();
    // The undo stack for a texture's graph edits, made on first use.
    QUndoStack* stackFor(const TextureProjectPtr& texture);

    ads::CDockAreaWidget* addDock(const QString& title,
                                  ads::DockWidgetArea area, QWidget* widget,
                                  ads::CDockAreaWidget* areaWidget);

private:
    void refreshAfterUndo();
    static constexpr int MaxRecentFiles = 10;

    // The active texture's stack. Graph, property and variable edits go here.
    QUndoStack* undoStack = nullptr;
    // Texture add/remove/rename and asset operations.
    QUndoStack* documentStack = nullptr;
    QUndoGroup* undoGroup = nullptr;
    QHash<TextureProjectPtr, QUndoStack*> textureStacks;
    TextureDocumentPtr document;

    ads::CDockManager* dockManager;
    LayoutManager* layouts = nullptr;
    // The toolbar's Export button; the layout switcher goes just before it.
    QAction* exportButtonAction = nullptr;
    QString adsDefaultStyleSheet; // ADS's own default sheet, captured before we theme it
    QMenu* recentFilesMenu;
    QToolBar* toolBar;
    QWidget* editor;

    GraphWidget* graphWidget;
    LibraryWidget* libraryWidget;
    PropertiesWidget* propWidget;
    VariablesWidget* variablesWidget;
    ads::CDockWidget* propertiesDock = nullptr;
    ads::CDockWidget* variablesDock = nullptr;
    View2DWidget* view2DWidget;
    View3DWidget* view3DWidget;
    ExportDialog* exportDialog;
    ProjectPanel* projectPanel = nullptr;
    QTimer* projectPanelRefresh = nullptr;
    ads::CDockWidget* projectDock = nullptr;
    ScenePanel* scenePanel = nullptr;
    class RenderPanel* renderPanel = nullptr;
    ads::CDockWidget* renderDock = nullptr;
    ads::CDockWidget* sceneDock = nullptr;
    ShaderEditorWidget* shaderEditor = nullptr;
    ads::CDockWidget* shaderEditorDock = nullptr;
    // Shaders edited in this event, and whether their interface changed.
    QHash<TextureProjectPtr, bool> pendingShaderCompiles;
    // Standalone preview (spec §B4.3): a shader no node in the edited graph
    // uses renders through a hidden graph on its own renderer.
    TextureRenderer* previewRenderer = nullptr;
    shaderpreview::Preview shaderPreview;
    TextureProjectPtr previewShader;
    void showShaderPreview(const TextureProjectPtr& shader);
    void clearShaderPreview();
    // A renderer lost its context to a GPU reset after rendering `nodeId`.
    void onGraphicsReset(const QString& nodeId);
    // The texture whose channels the 3D view has bound.
    TextureProjectPtr boundSceneTexture;
    // The scene light behind each light the 3D view has (hidden ones are
    // left out), and the one selected in the Scene panel.
    QStringList viewLightIds;
    QString selectedLightId;
    // After the saved layout was put back at startup.
    bool layoutsRestored = false;

    // Created lazily on first show; owned by this window so it survives being
    // hidden and reopened from the Home button.
    LauncherWindow* launcher = nullptr;

    // Set when a document is opened, cleared once the graph has finished
    // rendering and the thumbnail has been captured. Opening is asynchronous —
    // the viewport shows nothing useful until the last node is clean.
    bool thumbnailCapturePending = false;
    // Catalog row for the open document, from recordOpened/recordSaved; -1
    // when it has none (unsaved, an example, or the catalog is unavailable).
    // The index stores absolute paths, so a lookup by project->filePath can
    // miss; the id can't.
    qint64 catalogTextureId = -1;

    TextureRenderer* renderer;

    QProgressBar* progressBar;
    QLabel* statusLabel;

    // The active texture of `document`.
    TextureProjectPtr project;
    // The textures opened through graph-texture nodes, from the first one
    // opened directly (spec §A8 breadcrumb); each with the node opened
    // through.
    struct NavStep {
        QWeakPointer<TextureProject> texture;
        QString nodeId;
    };
    QList<NavStep> navTrail;
    bool navigating = false;
    void openThrough(const TextureProjectPtr& texture, const QString& nodeId);
    void updateBreadcrumb();

    // channel→node mapping last pushed to the 3D viewer and the graph's node
    // labels, so undo-stack moves that didn't touch it can skip the re-sync
    QMap<TextureChannel, ChannelRef> syncedChannels;
};
#endif // MAINWINDOW_H
