#include "renderpanel.h"

#include "toast.h"
#include "undo/documentcommands.h"
#include "viewer3d.h"

#include <QApplication>
#include <QBuffer>
#include <QCheckBox>
#include <QClipboard>
#include <QComboBox>
#include <QDir>
#include <QElapsedTimer>
#include <QFileDialog>
#include <QFileInfo>
#include <QFormLayout>
#include <QHBoxLayout>
#include <QImageWriter>
#include <QKeyEvent>
#include <QLabel>
#include <QMessageBox>
#include <QMimeData>
#include <QProgressBar>
#include <QPushButton>
#include <QSettings>
#include <QSpinBox>
#include <QUndoStack>
#include <QVBoxLayout>

const QList<QPair<QString, QSize>>& RenderPanel::presets()
{
    static const QList<QPair<QString, QSize>> list = {
        {"1080p (1920 x 1080)", QSize(1920, 1080)},
        {"1440p (2560 x 1440)", QSize(2560, 1440)},
        {"4K UHD (3840 x 2160)", QSize(3840, 2160)},
        {"Square 2048", QSize(2048, 2048)},
        {"Square 4096", QSize(4096, 4096)}};
    return list;
}

RenderPanel::RenderPanel(Viewer3D* viewer, QWidget* parent) : QWidget(parent), viewer(viewer)
{
    auto* layout = new QVBoxLayout(this);
    layout->setContentsMargins(6, 6, 6, 6);
    auto* form = new QFormLayout();
    form->setFieldGrowthPolicy(QFormLayout::AllNonFixedFieldsGrow);

    preset = new QComboBox(this);
    for (const auto& p : presets())
        preset->addItem(p.first, p.second);
    preset->addItem("Custom");
    form->addRow("Size", preset);

    auto* sizeRow = new QHBoxLayout();
    width = new QSpinBox(this);
    height = new QSpinBox(this);
    for (auto* box : {width, height}) {
        box->setRange(16, SceneRender::MaxSize);
        box->setSuffix(" px");
        box->setKeyboardTracking(false);
    }
    sizeRow->addWidget(width);
    sizeRow->addWidget(new QLabel("x", this));
    sizeRow->addWidget(height);
    form->addRow("", sizeRow);

    supersampling = new QComboBox(this);
    supersampling->addItems({"1x", "2x", "4x"});
    supersampling->setToolTip("Drawn at this many times the size, then averaged down");
    form->addRow("Supersampling", supersampling);

    format = new QComboBox(this);
    format->addItems({"PNG 8-bit", "PNG 16-bit", "JPG"});
    form->addRow("Format", format);

    transparent = new QCheckBox("Transparent background", this);
    transparent->setToolTip("The background becomes alpha; shadow catchers' shadows too");
    form->addRow("", transparent);
    frameGuide = new QCheckBox("Frame guide in the 3D view", this);
    frameGuide->setToolTip("Outline what the render shows, the rest dimmed");
    form->addRow("", frameGuide);
    layout->addLayout(form);

    notice = new QLabel(this);
    notice->setWordWrap(true);
    notice->setEnabled(false);
    layout->addWidget(notice);

    auto* buttons = new QHBoxLayout();
    renderButton = new QPushButton("Render", this);
    renderButton->setToolTip("Render at these settings (F12); Esc cancels");
    copyButton = new QPushButton("Copy", this);
    saveButton = new QPushButton("Save...", this);
    coverButton = new QPushButton("Use as Cover", this);
    coverButton->setToolTip("Keep this render in the file, as the cover the web gallery shows");
    buttons->addWidget(renderButton, 1);
    buttons->addWidget(copyButton);
    buttons->addWidget(saveButton);
    buttons->addWidget(coverButton);
    layout->addLayout(buttons);

    coverNote = new QLabel(this);
    coverNote->setWordWrap(true);
    coverNote->setTextFormat(Qt::RichText);
    coverNote->setText("This scene's render is the file's gallery cover. "
                       "<a href=\"remove\">Remove</a>");
    coverNote->hide();
    layout->addWidget(coverNote);

    progress = new QProgressBar(this);
    progress->setTextVisible(false);
    progress->setMaximumHeight(6);
    progress->hide();
    layout->addWidget(progress);

    preview = new QLabel(this);
    preview->setAlignment(Qt::AlignCenter);
    preview->setMinimumHeight(60);
    layout->addWidget(preview, 1);
    info = new QLabel(this);
    info->setEnabled(false);
    info->setAlignment(Qt::AlignCenter);
    layout->addWidget(info);

    copyButton->setEnabled(false);
    saveButton->setEnabled(false);
    coverButton->setEnabled(false);

    connect(preset, &QComboBox::activated, this, [this](int index) {
        const QSize size = preset->itemData(index).toSize();
        if (size.isEmpty())
            return; // Custom: the boxes
        edit("Render Size", [&](PresentationScene& s) {
            s.render.width = size.width();
            s.render.height = size.height();
        });
    });
    connect(width, &QSpinBox::valueChanged, this, [this](int v) {
        edit("Render Size", [&](PresentationScene& s) { s.render.width = v; });
    });
    connect(height, &QSpinBox::valueChanged, this, [this](int v) {
        edit("Render Size", [&](PresentationScene& s) { s.render.height = v; });
    });
    connect(supersampling, &QComboBox::activated, this, [this](int index) {
        edit("Supersampling", [&](PresentationScene& s) { s.supersampling = 1 << index; });
    });
    connect(format, &QComboBox::activated, this, [this](int index) {
        edit("Render Format", [&](PresentationScene& s) {
            s.render.format = index == 2 ? QStringLiteral("jpg") : QStringLiteral("png");
            s.render.bitDepth = index == 1 ? 16 : 8;
        });
    });
    connect(transparent, &QCheckBox::toggled, this, [this](bool on) {
        edit("Transparent Background",
             [&](PresentationScene& s) { s.render.transparentBackground = on; });
    });
    connect(frameGuide, &QCheckBox::toggled, this, [this](bool on) {
        edit("Frame Guide", [&](PresentationScene& s) { s.render.frameGuide = on; });
    });
    connect(renderButton, &QPushButton::clicked, this, [this]() {
        if (rendering)
            cancel();
        else
            render();
    });
    connect(copyButton, &QPushButton::clicked, this, &RenderPanel::copyToClipboard);
    connect(saveButton, &QPushButton::clicked, this, &RenderPanel::saveToFile);
    connect(coverButton, &QPushButton::clicked, this, &RenderPanel::useAsCover);
    connect(coverNote, &QLabel::linkActivated, this, [this]() {
        if (document && document->activeScene && stack)
            stack->push(new SceneCoverCommand(document, document->activeScene, QByteArray()));
    });
}

void RenderPanel::setDocument(const TextureDocumentPtr& doc, QUndoStack* documentStack)
{
    if (document)
        document->disconnect(this);
    document = doc;
    stack = documentStack;
    image = QImage();
    preview->clear();
    info->clear();
    copyButton->setEnabled(false);
    saveButton->setEnabled(false);
    coverButton->setEnabled(false);
    imageSceneId.clear();
    if (document) {
        connect(document.data(), &TextureDocument::sceneCoverChanged, this,
                &RenderPanel::refresh);
        connect(document.data(), &TextureDocument::activeSceneChanged, this,
                &RenderPanel::refresh);
        connect(document.data(), &TextureDocument::sceneChanged, this, [this](const ScenePtr& s) {
            if (s == document->activeScene)
                refresh();
        });
    }
    refresh();
}

void RenderPanel::refresh()
{
    const bool has = document && document->activeScene;
    for (QWidget* w : {static_cast<QWidget*>(preset), static_cast<QWidget*>(width),
                       static_cast<QWidget*>(height), static_cast<QWidget*>(supersampling),
                       static_cast<QWidget*>(format), static_cast<QWidget*>(transparent),
                       static_cast<QWidget*>(frameGuide), static_cast<QWidget*>(renderButton)})
        w->setEnabled(has && (!rendering || w == renderButton));
    coverNote->setVisible(has && document->sceneCovers.contains(document->activeScene->id));
    coverButton->setEnabled(has && !rendering && !image.isNull() &&
                            document->sceneById(imageSceneId));
    if (!has)
        return;
    updating = true;
    const PresentationScene& s = *document->activeScene;
    const QSize size(s.render.width, s.render.height);
    int presetIndex = int(presets().size()); // Custom
    for (int i = 0; i < presets().size(); ++i)
        if (presets()[i].second == size)
            presetIndex = i;
    preset->setCurrentIndex(presetIndex);
    width->setValue(size.width());
    height->setValue(size.height());
    supersampling->setCurrentIndex(s.supersampling >= 4 ? 2 : s.supersampling >= 2 ? 1 : 0);
    format->setCurrentIndex(s.render.format == QLatin1String("jpg") ? 2
                            : s.render.bitDepth == 16                ? 1
                                                                     : 0);
    transparent->setChecked(s.render.transparentBackground);
    frameGuide->setChecked(s.render.frameGuide);
    transparent->setEnabled(!jpg() && !rendering);
    updating = false;

    const QSize internal = size * s.supersampling;
    QStringList notes;
    if (jpg() && s.render.transparentBackground)
        notes << "JPG has no transparency: the background is drawn.";
    if (internal.width() > viewer->maxRenderTile() || internal.height() > viewer->maxRenderTile())
        notes << QString("Drawn at %1 x %2, in tiles.").arg(internal.width()).arg(internal.height());
    notice->setText(notes.join(' '));
    notice->setVisible(!notes.isEmpty());
}

bool RenderPanel::jpg() const
{
    return document && document->activeScene &&
           document->activeScene->render.format == QLatin1String("jpg");
}

void RenderPanel::edit(const QString& text, const std::function<void(PresentationScene&)>& change)
{
    if (updating || !document || !document->activeScene || !stack)
        return;
    const auto scene = document->activeScene;
    PresentationScene after = *scene;
    change(after);
    if (after != *scene)
        stack->push(new SceneEditCommand(document, scene, *scene, after, text));
}

void RenderPanel::render()
{
    if (rendering || !document || !document->activeScene)
        return;
    const PresentationScene& s = *document->activeScene;
    const QSize size(qBound(16, s.render.width, SceneRender::MaxSize),
                     qBound(16, s.render.height, SceneRender::MaxSize));
    const bool asJpg = jpg();
    const bool clear = s.render.transparentBackground && !asJpg;
    const bool deep = !asJpg && s.render.bitDepth == 16;

    rendering = true;
    cancelled = false;
    renderButton->setText("Cancel");
    copyButton->setEnabled(false);
    saveButton->setEnabled(false);
    coverButton->setEnabled(false);
    progress->setRange(0, 0);
    progress->show();
    refresh();
    setFocus(); // for Esc

    // Transparent: the background goes, whatever the scene shows.
    const ViewSettings saved = viewer->viewSettings();
    if (clear) {
        ViewSettings v = saved;
        v.background = ViewSettings::Background::Transparent;
        viewer->setViewSettings(v);
    }
    QElapsedTimer timer;
    timer.start();
    const QImage result =
        viewer->renderImage(size, s.supersampling, !clear, deep, [this](int done, int total) {
            progress->setRange(0, total);
            progress->setValue(done);
            // Let Esc and the Cancel button through between tiles.
            QApplication::processEvents(QEventLoop::ExcludeSocketNotifiers);
            return !cancelled;
        });
    viewer->setViewSettings(saved);
    const qint64 ms = timer.elapsed();

    rendering = false;
    renderButton->setText("Render");
    progress->hide();
    refresh();
    if (result.isNull()) {
        info->setText(cancelled ? "Cancelled" : "The render failed");
        return;
    }
    image = result;
    imageSceneId = document->activeScene ? document->activeScene->id : QString();
    copyButton->setEnabled(true);
    saveButton->setEnabled(true);
    refresh();
    preview->setPixmap(QPixmap::fromImage(
        image.convertToFormat(QImage::Format_RGBA8888)
            .scaled(QSize(qMax(64, preview->width()), qMax(48, preview->height())),
                    Qt::KeepAspectRatio, Qt::SmoothTransformation)));
    const int tiles = viewer->lastRenderTiles();
    info->setText(QString("%1 x %2%3, %4, %5 s")
                      .arg(image.width())
                      .arg(image.height())
                      .arg(deep ? ", 16-bit" : "")
                      .arg(tiles == 1 ? QString("1 tile") : QString("%1 tiles").arg(tiles))
                      .arg(ms / 1000.0, 0, 'f', 1));
}

void RenderPanel::cancel() { cancelled = true; }

void RenderPanel::keyPressEvent(QKeyEvent* event)
{
    if (event->key() == Qt::Key_Escape && rendering) {
        cancel();
        return;
    }
    QWidget::keyPressEvent(event);
}

void RenderPanel::copyToClipboard()
{
    if (image.isNull())
        return;
    // PNG bytes keep the alpha (and 16 bits) in apps that read them; the
    // image is the fallback for apps that only read bitmaps.
    QByteArray png;
    QBuffer buffer(&png);
    buffer.open(QIODevice::WriteOnly);
    image.save(&buffer, "PNG");
    auto* mime = new QMimeData();
    mime->setData("image/png", png);
    mime->setImageData(image.convertToFormat(QImage::Format_RGBA8888));
    QApplication::clipboard()->setMimeData(mime);
    showToast(this, image.hasAlphaChannel() && document && document->activeScene &&
                            document->activeScene->render.transparentBackground && !jpg()
                        ? "Copied with transparency (some apps drop it)"
                        : "Copied to clipboard");
}

void RenderPanel::saveToFile()
{
    if (image.isNull())
        return;
    const bool asJpg = jpg();
    const QString ext = asJpg ? "jpg" : "png";
    QSettings settings;
    const QString dir = settings.value("view3d/lastSaveDir", QDir::homePath()).toString();
    QString name = suggestedFileName ? suggestedFileName() : QString();
    if (name.isEmpty())
        name = "render";
    QString path = QFileDialog::getSaveFileName(
        this, "Save Render", QDir(dir).filePath(name + "." + ext),
        asJpg ? "JPG Images (*.jpg *.jpeg)" : "PNG Images (*.png)");
    if (path.isEmpty())
        return;
    if (!path.endsWith("." + ext, Qt::CaseInsensitive) &&
        !(asJpg && path.endsWith(".jpeg", Qt::CaseInsensitive)))
        path += "." + ext;
    settings.setValue("view3d/lastSaveDir", QFileInfo(path).absolutePath());

    QImageWriter writer(path, asJpg ? "jpg" : "png");
    if (asJpg)
        writer.setQuality(95);
    const QImage out = asJpg ? image.convertToFormat(QImage::Format_RGB888) : image;
    if (!writer.write(out)) {
        QMessageBox::warning(this, "Save Render",
                             QString("Could not save the image to:\n%1\n\n%2")
                                 .arg(path, writer.errorString()));
        return;
    }
    showToast(this, "Saved " + QFileInfo(path).fileName());
}

void RenderPanel::useAsCover()
{
    const ScenePtr scene = document ? document->sceneById(imageSceneId) : ScenePtr();
    if (image.isNull() || !scene || !stack)
        return;
    stack->push(new SceneCoverCommand(document, scene, PresentationScene::coverFromRender(image)));
    showToast(this, "Saved in the file as the gallery cover");
}
