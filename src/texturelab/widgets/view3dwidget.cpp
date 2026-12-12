#include "view3dwidget.h"
#include "toast.h"
#include "viewer3d.h"
#include <QAction>
#include <QActionGroup>
#include <QApplication>
#include <QBuffer>
#include <QClipboard>
#include <QDir>
#include <QFileDialog>
#include <QMessageBox>
#include <QMimeData>
#include <QSettings>
#include <QToolBar>
#include <QMenu>
#include <QMenuBar>
#include <QString>
#include <QVector>

namespace {

// Available meshes. `modelType` is the id Viewer3D::setModel() switches on.
struct ModelInfo {
    QString displayName;
    QString modelType;
};

const QVector<ModelInfo>& models()
{
    static const QVector<ModelInfo> modelList = {
        {"Sphere", "sphere"},
        {"Plane (XY)", "plane_xy"},
        {"Plane (YZ)", "plane_yz"},
        {"Plane (XZ)", "plane_xz"},
        {"Cylinder", "cylinder"},
        {"Cube", "cube"},
        {"CubeSphere", "cubesphere"}};
    return modelList;
}

// Available HDR environments.
//
// `rotation` is a yaw in degrees about the up axis, applied to both the skybox
// and the IBL lookups (Renderer::envRotation). Several of these HDRIs point
// their darkest quarter at the default camera, which sits on -Z, so the model
// opened as a silhouette. Each value was picked by maximising the diffuse
// irradiance on a normal 30 degrees off the camera-facing one, which lands the
// sky's brightest arc behind and to the left of the camera as a key light.
struct EnvInfo {
    QString displayName;
    QString resourcePath;
    float rotation;
};

const QVector<EnvInfo>& environments()
{
    static const QVector<EnvInfo> envList = {
        {"Docklands 01", ":env/docklands_01_1k.hdr", -100.0f},
        {"Golden Bay", ":env/golden_bay_1k.hdr", -85.0f},
        {"Little Paris Eiffel Tower", ":env/little_paris_eiffel_tower_1k.hdr",
         -95.0f},
        {"Sepulchral Chapel Basement", ":env/sepulchral_chapel_basement_1k.hdr",
         25.0f},
        {"St Peters Square Night", ":env/st_peters_square_night_1k.hdr",
         -95.0f},
        {"Stadium 01", ":env/stadium_01_1k.hdr", -120.0f},
        {"Studio Kontrast 03", ":env/studio_kontrast_03_1k.hdr", 100.0f},
        {"Sunny Rose Garden", ":env/sunny_rose_garden_1k.hdr", -95.0f},
        {"University Workshop", ":env/university_workshop_1k.hdr", 140.0f},
        {"Winter River", ":env/winter_river_1k.hdr", -100.0f}};
    return envList;
}

// The env the viewer opens on. Kept in sync with kFallbackEnvPath/Rotation in
// viewer3d.cpp, which covers hosts that never call setDefaultEnvironment().
const EnvInfo& defaultEnvironment()
{
    const QString defaultPath =
        QStringLiteral(":env/studio_kontrast_03_1k.hdr");
    for (const EnvInfo& env : environments()) {
        if (env.resourcePath == defaultPath)
            return env;
    }
    return environments().first();
}

} // namespace

View3DWidget::View3DWidget()
{
    this->viewer = new Viewer3D();
    this->viewer->setFocusPolicy(Qt::ClickFocus);
    this->setCentralWidget(viewer);

    // 📷 Copy / 💾 Save (spec §C5.4). Compact, like the 2D view's.
    toolbar = new QToolBar(this);
    toolbar->setObjectName("View2DToolbar");
    toolbar->setMovable(false);
    toolbar->setIconSize(QSize(18, 18));
    addToolBar(Qt::TopToolBarArea, toolbar);

    QAction* copyAction = toolbar->addAction(QIcon(":/icons/copy.svg"), "Copy Image");
    copyAction->setToolTip("Copy the 3D view to the clipboard (Ctrl+Shift+C)");
    copyAction->setShortcut(QKeySequence("Ctrl+Shift+C"));
    copyAction->setShortcutContext(Qt::WidgetWithChildrenShortcut);
    connect(copyAction, &QAction::triggered, this, &View3DWidget::copyToClipboard);

    QAction* saveAction = toolbar->addAction(QIcon(":/icons/save.svg"), "Save Image...");
    saveAction->setToolTip("Save the 3D view as a PNG (Ctrl+Alt+S)");
    saveAction->setShortcut(QKeySequence("Ctrl+Alt+S"));
    saveAction->setShortcutContext(Qt::WidgetWithChildrenShortcut);
    connect(saveAction, &QAction::triggered, this, &View3DWidget::saveToFile);
    // Shortcuts on toolbar actions only fire when the action is on a widget
    // in the focus chain; add them to the view too.
    addAction(copyAction);
    addAction(saveAction);

    const EnvInfo& defaultEnv = defaultEnvironment();
    this->viewer->setDefaultEnvironment(defaultEnv.resourcePath,
                                        defaultEnv.rotation);

    // Create menu bar
    QMenuBar* menuBar = new QMenuBar(this);
    this->setMenuBar(menuBar);

    // Model menu. Exclusive like the environment menu below, so the mesh in
    // use carries a check mark. The initial check matches the mesh Viewer3D
    // builds in its constructor.
    QMenu* modelMenu = menuBar->addMenu("Model");
    QActionGroup* modelGroup = new QActionGroup(this);
    const QString defaultModelType = QStringLiteral("sphere");

    for (const ModelInfo& model : models()) {
        QAction* modelAction = modelMenu->addAction(model.displayName);
        modelAction->setCheckable(true);
        modelAction->setChecked(model.modelType == defaultModelType);
        modelGroup->addAction(modelAction);
        QString modelType = model.modelType;
        connect(modelAction, &QAction::triggered,
                [this, modelType]() { this->viewer->setModel(modelType); });
    }

    // Environment menu. The entries form an exclusive group so the sky in use
    // carries a check mark.
    QMenu* envMenu = menuBar->addMenu("Environment");
    QActionGroup* envGroup = new QActionGroup(this);

    for (const EnvInfo& env : environments()) {
        QAction* envAction = envMenu->addAction(env.displayName);
        envAction->setCheckable(true);
        envAction->setChecked(env.resourcePath == defaultEnv.resourcePath);
        envGroup->addAction(envAction);
        QString path = env.resourcePath;
        float rotation = env.rotation;
        connect(envAction, &QAction::triggered, [this, path, rotation]() {
            this->viewer->loadEnvironment(path, rotation);
        });
    }
}

void View3DWidget::reRender() { this->viewer->reRender(); }

QImage View3DWidget::captureImage() const
{
    const QSize size = (QSizeF(viewer->size()) * viewer->devicePixelRatioF()).toSize();
    return viewer->renderImage(size, kCaptureSupersampling);
}

void View3DWidget::copyToClipboard()
{
    const QImage image = captureImage();
    if (image.isNull())
        return;

    // PNG bytes keep the alpha in apps that read them (browsers, Figma,
    // Discord); the image is the fallback for apps that only read bitmaps.
    QByteArray png;
    QBuffer buffer(&png);
    buffer.open(QIODevice::WriteOnly);
    image.save(&buffer, "PNG");
    auto* mime = new QMimeData();
    mime->setData("image/png", png);
    mime->setImageData(image);
    QApplication::clipboard()->setMimeData(mime);

    const bool transparent =
        viewer->viewSettings().background == ViewSettings::Background::Transparent;
    showToast(this, transparent ? "Copied with transparency (some apps drop it)"
                                : "Copied to clipboard");
}

void View3DWidget::saveToFile()
{
    QSettings settings;
    const QString dir =
        settings.value("view3d/lastSaveDir", QDir::homePath()).toString();
    QString name = suggestedFileName ? suggestedFileName() : QString();
    if (name.isEmpty())
        name = "render";

    QString path = QFileDialog::getSaveFileName(this, "Save 3D View",
                                                QDir(dir).filePath(name + ".png"),
                                                "PNG Images (*.png)");
    if (path.isEmpty())
        return;
    if (!path.endsWith(".png", Qt::CaseInsensitive))
        path += ".png";
    settings.setValue("view3d/lastSaveDir", QFileInfo(path).absolutePath());

    const QImage image = captureImage();
    if (image.isNull() || !image.save(path, "PNG")) {
        QMessageBox::warning(this, "Save 3D View",
                             QString("Could not save the image to:\n%1").arg(path));
        return;
    }
    showToast(this, "Saved " + QFileInfo(path).fileName());
}