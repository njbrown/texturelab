#include "view3dwidget.h"
#include "scene.h"
#include "toast.h"
#include "viewer3d.h"
#include <QAction>
#include <QApplication>
#include <QBuffer>
#include <QClipboard>
#include <QDir>
#include <QFileDialog>
#include <QMessageBox>
#include <QMimeData>
#include <QSettings>
#include <QToolBar>
#include <QString>
#include <QVector>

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

    // The scene's settings (model, environment, background...) are in the
    // Scene panel and Properties (spec §C5.2): this view only shows it.
    toolbar->addSeparator();
    QAction* presentAction = toolbar->addAction("Present");
    presentAction->setToolTip("Open the Presentation layout (Ctrl+3)");
    connect(presentAction, &QAction::triggered, this, &View3DWidget::presentRequested);

    // What the Preview scene shows, until a document applies its scene.
    const PresentationScene preview = PresentationScene::preview();
    if (const auto* env = PresentationScene::findEnvironment(preview.environment))
        viewer->setDefaultEnvironment(env->resourcePath, preview.environmentRotation);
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