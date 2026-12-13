#include "projectpanel.h"

#include "package/assetstore.h"
#include "themedicon.h"

#include <QContextMenuEvent>
#include <QDragEnterEvent>
#include <QDropEvent>
#include <QFileInfo>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QKeyEvent>
#include <QLocale>
#include <QLineEdit>
#include <QMenu>
#include <QMimeData>
#include <QPainter>
#include <QRegularExpression>
#include <QScrollBar>
#include <QTimer>
#include <QSettings>
#include <QToolButton>
#include <QTreeWidget>
#include <QUrl>
#include <QVBoxLayout>

namespace {

enum Role {
    KindRole = Qt::UserRole + 1, // "texture" / "image" / "library" / "section"
    IdRole,                      // texture id / asset id / library name
    ShaderRole,                  // true on shader textures
    UnusedRole,
};

constexpr int kIconSize = 32;

// Image file types the panel takes (spec §A8). The store keeps PNG, JPEG and
// WebP verbatim and converts the rest to PNG.
bool isImagePath(const QString& path)
{
    static const QStringList exts = {"png", "jpg", "jpeg", "webp", "tga", "tif",
                                     "tiff", "bmp", "glb", "hdr"};
    return exts.contains(QFileInfo(path).suffix().toLower());
}

QIcon squareIcon(const QImage& image)
{
    if (image.isNull())
        return QIcon();
    QPixmap pm(kIconSize, kIconSize);
    pm.fill(Qt::transparent);
    QPainter p(&pm);
    p.setRenderHint(QPainter::SmoothPixmapTransform);
    const QImage scaled = image.scaled(kIconSize, kIconSize, Qt::KeepAspectRatio,
                                       Qt::SmoothTransformation);
    p.drawImage((kIconSize - scaled.width()) / 2, (kIconSize - scaled.height()) / 2,
                scaled);
    return QIcon(pm);
}

QToolButton* toolButton(const QString& icon, const QString& tip, QWidget* parent)
{
    auto* b = new QToolButton(parent);
    b->setIcon(themedToolIcon(icon));
    b->setToolTip(tip);
    b->setAutoRaise(true);
    return b;
}

// Dragging image items carries their asset ids, one per line.
class AssetTree : public QTreeWidget {
public:
    using QTreeWidget::QTreeWidget;
    bool isEditing() const { return state() == EditingState; }

protected:
    QStringList mimeTypes() const override
    {
        return {ProjectPanel::kAssetMime, ProjectPanel::kShaderMime};
    }
    QMimeData* mimeData(const QList<QTreeWidgetItem*>& items) const override
    {
        // A texture (a shader or a graph): a node using it.
        if (items.size() == 1 && items.first()->data(0, KindRole).toString() == "texture") {
            auto* data = new QMimeData();
            data->setData(ProjectPanel::kShaderMime,
                          items.first()->data(0, IdRole).toString().toUtf8());
            return data;
        }
        QStringList ids;
        for (auto* item : items)
            if (item->data(0, KindRole).toString() == "image")
                ids << item->data(0, IdRole).toString();
        if (ids.isEmpty())
            return nullptr;
        auto* data = new QMimeData();
        data->setData(ProjectPanel::kAssetMime, ids.join('\n').toUtf8());
        return data;
    }
};

} // namespace

ProjectPanel::ProjectPanel(QWidget* parent) : QWidget(parent)
{
    setAcceptDrops(true);

    auto* layout = new QVBoxLayout(this);
    layout->setContentsMargins(4, 4, 4, 4);
    layout->setSpacing(4);

    auto* bar = new QHBoxLayout();
    bar->setSpacing(2);
    search = new QLineEdit(this);
    search->setPlaceholderText("search");
    search->setClearButtonEnabled(true);
    connect(search, &QLineEdit::textChanged, this, [this]() { applyFilter(); });
    bar->addWidget(search, 1);

    auto* newTexture = toolButton(":/icons/plus.svg", "New Texture", this);
    connect(newTexture, &QToolButton::clicked, this, &ProjectPanel::newTextureRequested);
    bar->addWidget(newTexture);

    auto* import = toolButton(":/icons/image.svg", "Import Images, Models or Environments...", this);
    connect(import, &QToolButton::clicked, this,
            [this]() { emit importImagesRequested({}); });
    bar->addWidget(import);

    removeUnusedButton = toolButton(":/icons/trash.svg", "Remove Unused Images", this);
    connect(removeUnusedButton, &QToolButton::clicked, this,
            &ProjectPanel::removeUnusedRequested);
    bar->addWidget(removeUnusedButton);
    layout->addLayout(bar);

    tree = new AssetTree(this);
    tree->setHeaderHidden(true);
    tree->setColumnCount(1);
    tree->setIconSize(QSize(kIconSize, kIconSize));
    tree->setSelectionMode(QAbstractItemView::ExtendedSelection);
    tree->setContextMenuPolicy(Qt::CustomContextMenu);
    tree->setEditTriggers(QAbstractItemView::EditKeyPressed |
                          QAbstractItemView::SelectedClicked);
    tree->setDragEnabled(true);
    tree->setDragDropMode(QAbstractItemView::DragOnly);
    tree->setUniformRowHeights(false);
    tree->installEventFilter(this);
    layout->addWidget(tree, 1);

    connect(tree, &QTreeWidget::customContextMenuRequested, this,
            &ProjectPanel::showContextMenu);
    connect(tree, &QTreeWidget::itemChanged, this, &ProjectPanel::onItemChanged);
    connect(tree, &QTreeWidget::itemClicked, this, [this](QTreeWidgetItem* item) {
        if (auto t = textureFor(item))
            emit textureActivated(t);
        else if (const QString lib = libraryFor(item); !lib.isEmpty())
            emit shaderLibraryActivated(lib);
    });
    // Double-click a model or environment: show it in the 3D view.
    connect(tree, &QTreeWidget::itemDoubleClicked, this, [this](QTreeWidgetItem* item) {
        const QString id = assetFor(item);
        const QString kind = AssetStore::instance().info(id).kind;
        if (kind == QLatin1String("model") || kind == QLatin1String("environment"))
            emit useInSceneRequested(id);
    });
    connect(tree, &QTreeWidget::itemExpanded, this, [this]() { saveCollapsed(); });
    connect(tree, &QTreeWidget::itemCollapsed, this, [this]() { saveCollapsed(); });
}

void ProjectPanel::setDocument(const TextureDocumentPtr& doc)
{
    if (document)
        disconnect(document.data(), nullptr, this, nullptr);
    document = doc;
    thumbnails.clear();
    if (document) {
        auto* d = document.data();
        connect(d, &TextureDocument::texturesChanged, this, &ProjectPanel::refresh);
        connect(d, &TextureDocument::assetsChanged, this, &ProjectPanel::refresh);
        connect(d, &TextureDocument::assetRefsChanged, this, &ProjectPanel::refresh);
        connect(d, &TextureDocument::shaderLibrariesChanged, this, &ProjectPanel::refresh);
        connect(d, &TextureDocument::shaderChanged, this,
                [this](const TextureProjectPtr&, bool interfaceChanged) {
                    if (interfaceChanged) // includes may have changed
                        refresh();
                });
    }
    refresh();
}

void ProjectPanel::setActiveTexture(const TextureProjectPtr& texture)
{
    const bool changed = texture != active;
    active = texture;
    refresh();
    if (!changed || !texture)
        return;

    // The selection follows the texture being edited, wherever the switch
    // came from (the panel, undo, a new or deleted texture).
    for (int i = 0; texturesSection && i < texturesSection->childCount(); ++i) {
        auto* item = texturesSection->child(i);
        if (item->data(0, IdRole).toString() != texture->textureId)
            continue;
        QSignalBlocker block(tree);
        tree->clearSelection();
        tree->setCurrentItem(item);
        item->setSelected(true);
        tree->scrollToItem(item);
    }
}

void ProjectPanel::setTextureThumbnail(const TextureProjectPtr& texture, const QImage& image)
{
    if (!texture)
        return;
    thumbnails.insert(texture->textureId, image);
    for (int i = 0; texturesSection && i < texturesSection->childCount(); ++i) {
        auto* item = texturesSection->child(i);
        if (item->data(0, IdRole).toString() == texture->textureId) {
            QSignalBlocker block(tree);
            item->setIcon(0, squareIcon(image));
        }
    }
}

void ProjectPanel::refresh()
{
    // Not under the user's fingers: a rename in progress would be lost.
    if (static_cast<AssetTree*>(tree)->isEditing()) {
        QTimer::singleShot(500, this, &ProjectPanel::refresh);
        return;
    }
    QSignalBlocker block(tree);
    rebuilding = true;
    const int scroll = tree->verticalScrollBar()->value();

    const QSettings settings;
    const QStringList collapsed =
        settings.value("projectPanel/collapsed").toStringList();

    // Keep the selection across rebuilds.
    QSet<QString> selected;
    for (auto* item : tree->selectedItems())
        selected.insert(item->data(0, KindRole).toString() + ":" +
                        item->data(0, IdRole).toString());
    // And the current item: it's what the keyboard (Delete, F2) acts on.
    QString current;
    if (auto* item = tree->currentItem())
        current = item->data(0, KindRole).toString() + ":" + item->data(0, IdRole).toString();
    QTreeWidgetItem* restoreCurrent = nullptr;

    tree->clear();
    texturesSection = nullptr;
    imagesSection = nullptr;
    librariesSection = nullptr;
    modelsSection = nullptr;
    environmentsSection = nullptr;
    if (!document) {
        rebuilding = false;
        return;
    }

    auto section = [&](const QString& title, const QString& key) {
        auto* item = new QTreeWidgetItem(tree, {title});
        item->setData(0, KindRole, "section");
        item->setData(0, IdRole, key);
        item->setFlags(Qt::ItemIsEnabled);
        QFont f = item->font(0);
        f.setBold(true);
        item->setFont(0, f);
        item->setExpanded(!collapsed.contains(key));
        return item;
    };

    // Textures.
    texturesSection = section("Textures", "textures");
    const auto entry = document->entryTexture();
    for (const auto& t : document->textures) {
        auto* item = new QTreeWidgetItem(texturesSection, {t->name});
        item->setData(0, KindRole, "texture");
        item->setData(0, IdRole, t->textureId);
        item->setFlags(Qt::ItemIsEnabled | Qt::ItemIsSelectable | Qt::ItemIsEditable);
        if (t->isShader()) {
            item->setData(0, ShaderRole, true);
            item->setFlags(item->flags() | Qt::ItemIsDragEnabled);
            item->setIcon(0, themedToolIcon(":/icons/code.svg"));
            const int uses = int(document->textureInstances(t->textureId).size());
            item->setToolTip(0, QStringLiteral("%1\nShader texture, used by %2 node%3")
                                    .arg(t->name)
                                    .arg(uses)
                                    .arg(uses == 1 ? "" : "s"));
            if (selected.contains("texture:" + t->textureId))
                item->setSelected(true);
            if (current == "texture:" + t->textureId)
                restoreCurrent = item;
            continue;
        }
        // Dragged into a graph, a node using it (spec §A8).
        item->setFlags(item->flags() | Qt::ItemIsDragEnabled);
        const QImage thumb = thumbnails.value(t->textureId);
        item->setIcon(0, thumb.isNull() ? themedToolIcon(":/icons/layers.svg")
                                        : squareIcon(thumb));
        QString tip = QStringLiteral("%1\n%2 x %2, library %3")
                          .arg(t->name)
                          .arg(t->textureWidth)
                          .arg(t->libraryVersion);
        if (const int uses = int(document->textureInstances(t->textureId).size()))
            tip += QStringLiteral("\nUsed as a node %1 time%2").arg(uses).arg(uses == 1 ? "" : "s");
        if (t == entry && document->textures.size() > 1)
            tip += "\nOpens first, and is the file's thumbnail";
        item->setToolTip(0, tip);
        if (t == active) {
            QFont f = item->font(0);
            f.setBold(true);
            item->setFont(0, f);
        }
        if (t == entry && document->textures.size() > 1)
            item->setText(0, t->name + QStringLiteral("  ★"));
        if (selected.contains("texture:" + t->textureId))
            item->setSelected(true);
        if (current == "texture:" + t->textureId)
            restoreCurrent = item;
    }

    // Images.
    imagesSection = section("Images", "images");
    const QSet<QString> used = document->usedAssetIds();
    AssetStore& store = AssetStore::instance();
    bool anyUnused = false;
    const auto activeScene = document->activeScene;
    for (const QString& id : document->assetIds()) {
        const auto info = store.info(id);
        const bool unused = !used.contains(id);
        anyUnused = anyUnused || unused;
        // Models and environments: their own sections (spec §A8).
        QTreeWidgetItem* parent = imagesSection;
        if (info.kind == QLatin1String("model")) {
            if (!modelsSection)
                modelsSection = section("Models", "models");
            parent = modelsSection;
        }
        else if (info.kind == QLatin1String("environment")) {
            if (!environmentsSection)
                environmentsSection = section("Environments", "environments");
            parent = environmentsSection;
        }
        auto* item = new QTreeWidgetItem(parent, {document->assetName(id)});
        item->setData(0, KindRole, "image");
        item->setData(0, IdRole, id);
        item->setData(0, UnusedRole, unused);
        item->setFlags(Qt::ItemIsEnabled | Qt::ItemIsSelectable | Qt::ItemIsEditable |
                       Qt::ItemIsDragEnabled);
        if (store.contains(id) && info.kind == QLatin1String("model")) {
            item->setIcon(0, themedToolIcon(":/icons/model.svg"));
            bool shown = false;
            if (activeScene)
                for (const auto& o : activeScene->objects)
                    shown |= o.mesh == AssetStore::refForId(id);
            item->setToolTip(0, QStringLiteral("%1\n%2 vertices, %3 triangles, %4 KB%5%6")
                                    .arg(document->assetName(id))
                                    .arg(QLocale().toString(info.vertexCount))
                                    .arg(QLocale().toString(info.triangleCount))
                                    .arg(QLocale().toString((info.size + 1023) / 1024))
                                    .arg(shown ? "\nIn the 3D view" : "")
                                    .arg(unused ? "\nUnused" : ""));
        }
        else if (store.contains(id) && info.kind == QLatin1String("environment")) {
            item->setIcon(0, themedToolIcon(":/icons/environment.svg"));
            item->setToolTip(0, QStringLiteral("%1\n%2 x %3 HDR%4")
                                    .arg(document->assetName(id))
                                    .arg(info.width)
                                    .arg(info.height)
                                    .arg(unused ? "\nUnused" : ""));
        }
        else if (store.contains(id)) {
            item->setIcon(0, squareIcon(store.image(id)));
            item->setToolTip(0, QStringLiteral("%1\n%2 x %3, %4-bit%5")
                                    .arg(document->assetName(id))
                                    .arg(info.width)
                                    .arg(info.height)
                                    .arg(info.bitDepth)
                                    .arg(unused ? "\nUnused" : ""));
        }
        else {
            item->setToolTip(0, "Missing: the file refers to an image it doesn't contain");
        }
        if (unused) {
            item->setText(0, document->assetName(id) + "  (unused)");
            item->setForeground(0, palette().color(QPalette::Disabled, QPalette::Text));
        }
        if (selected.contains("image:" + id))
            item->setSelected(true);
        if (current == "image:" + id)
            restoreCurrent = item;
    }
    removeUnusedButton->setEnabled(anyUnused);

    // Shader libraries: code shaders include (`#include`-like, picked in
    // the Interface panel). Shown once there's a shader texture to use them.
    bool anyShader = !document->shaderLibraries.isEmpty();
    for (const auto& t : document->textures)
        anyShader |= t->isShader();
    if (anyShader) {
        librariesSection = section("Shader Libraries", "libraries");
        for (const auto& lib : document->shaderLibraries) {
            auto* item = new QTreeWidgetItem(librariesSection, {lib.name});
            item->setData(0, KindRole, "library");
            item->setData(0, IdRole, lib.name);
            item->setFlags(Qt::ItemIsEnabled | Qt::ItemIsSelectable | Qt::ItemIsEditable);
            item->setIcon(0, themedToolIcon(":/icons/code.svg"));
            QStringList users;
            for (const auto& t : document->textures)
                if (t->isShader() && t->shader)
                    for (const auto& inc : t->shader->includes)
                        if (inc.name == lib.name)
                            users << t->name;
            for (const auto& other : document->shaderLibraries)
                if (other.includes.contains(lib.name))
                    users << other.name + QStringLiteral(".lib.glsl");
            item->setToolTip(0, QStringLiteral("%1.lib.glsl\nShader library, %2")
                                    .arg(lib.name,
                                         users.isEmpty()
                                             ? QStringLiteral("not included anywhere")
                                             : QStringLiteral("included by ") +
                                                   users.join(QStringLiteral(", "))));
            if (selected.contains("library:" + lib.name))
                item->setSelected(true);
            if (current == "library:" + lib.name)
                restoreCurrent = item;
        }
    }

    if (restoreCurrent)
        tree->selectionModel()->setCurrentIndex(tree->indexFromItem(restoreCurrent),
                                                QItemSelectionModel::NoUpdate);

    rebuilding = false;
    applyFilter();
    tree->verticalScrollBar()->setValue(scroll);
}

void ProjectPanel::editTextureName(const TextureProjectPtr& texture)
{
    for (int i = 0; texturesSection && i < texturesSection->childCount(); ++i) {
        auto* item = texturesSection->child(i);
        if (item->data(0, IdRole).toString() == texture->textureId) {
            QSignalBlocker block(tree);
            item->setText(0, texture->name); // without the entry star
            tree->setCurrentItem(item);
            tree->editItem(item);
            return;
        }
    }
}

void ProjectPanel::applyFilter()
{
    const QString text = search->text().trimmed();
    for (auto* section : {texturesSection, imagesSection, librariesSection, modelsSection,
                          environmentsSection}) {
        if (!section)
            continue;
        for (int i = 0; i < section->childCount(); ++i) {
            auto* item = section->child(i);
            item->setHidden(!text.isEmpty() &&
                            !item->text(0).contains(text, Qt::CaseInsensitive));
        }
    }
}

void ProjectPanel::saveCollapsed()
{
    if (rebuilding)
        return;
    QStringList collapsed;
    for (auto* section : {texturesSection, imagesSection, librariesSection, modelsSection,
                          environmentsSection})
        if (section && !section->isExpanded())
            collapsed << section->data(0, IdRole).toString();
    QSettings().setValue("projectPanel/collapsed", collapsed);
}

TextureProjectPtr ProjectPanel::textureFor(const QTreeWidgetItem* item) const
{
    if (!item || !document || item->data(0, KindRole).toString() != "texture")
        return {};
    return document->textureById(item->data(0, IdRole).toString());
}

QString ProjectPanel::assetFor(const QTreeWidgetItem* item) const
{
    if (!item || item->data(0, KindRole).toString() != "image")
        return QString();
    return item->data(0, IdRole).toString();
}

QString ProjectPanel::libraryFor(const QTreeWidgetItem* item) const
{
    if (!item || item->data(0, KindRole).toString() != "library")
        return QString();
    return item->data(0, IdRole).toString();
}

QStringList ProjectPanel::selectedAssetIds() const
{
    QStringList ids;
    for (auto* item : tree->selectedItems())
        if (const QString id = assetFor(item); !id.isEmpty())
            ids << id;
    return ids;
}

void ProjectPanel::onItemChanged(QTreeWidgetItem* item, int)
{
    if (rebuilding)
        return;
    const QString name = item->text(0).trimmed();
    if (auto t = textureFor(item)) {
        if (!name.isEmpty() && name != t->name)
            emit renameTextureRequested(t, name);
        else
            QMetaObject::invokeMethod(this, &ProjectPanel::refresh, Qt::QueuedConnection);
        return;
    }
    if (const QString lib = libraryFor(item); !lib.isEmpty()) {
        // Library names are include keys: letters, digits, _ and -.
        QString clean = name;
        clean.replace(QRegularExpression(QStringLiteral("\\.lib\\.glsl$")), QString());
        clean.replace(QRegularExpression(QStringLiteral("\\s+")), QStringLiteral("-"));
        clean.remove(QRegularExpression(QStringLiteral("[^A-Za-z0-9_-]")));
        if (isValidLibraryName(clean) && clean != lib)
            emit renameShaderLibraryRequested(lib, document->uniqueLibraryName(clean));
        else
            QMetaObject::invokeMethod(this, &ProjectPanel::refresh, Qt::QueuedConnection);
        return;
    }
    const QString id = assetFor(item);
    if (!id.isEmpty()) {
        if (!name.isEmpty() && name != document->assetName(id))
            emit renameImageRequested(id, name);
        else
            QMetaObject::invokeMethod(this, &ProjectPanel::refresh, Qt::QueuedConnection);
    }
}

bool ProjectPanel::canDelete(const TextureProjectPtr& t) const
{
    // A document keeps one graph; shader textures can all go.
    return t && (t->isShader() || document->graphTextureCount() > 1);
}

void ProjectPanel::showContextMenu(const QPoint& pos)
{
    auto* item = tree->itemAt(pos);
    QMenu menu(this);

    if (auto t = textureFor(item)) {
        menu.addAction("Open", [this, t]() { emit textureActivated(t); });
        menu.addAction("Rename", [this, item]() {
            if (auto tex = textureFor(item))
                editTextureName(tex);
        });
        menu.addAction("Duplicate", [this, t]() { emit duplicateTextureRequested(t); });
        auto* entry = menu.addAction("Set as Entry Texture",
                                     [this, t]() { emit entryTextureRequested(t); });
        entry->setEnabled(!t->isShader() && document->entryTexture() != t);
        menu.addSeparator();
        auto* del = menu.addAction("Delete", [this, t]() { emit deleteTextureRequested(t); });
        del->setEnabled(canDelete(t));
    }
    else if (const QString lib = libraryFor(item); !lib.isEmpty()) {
        menu.addAction("Open", [this, lib]() { emit shaderLibraryActivated(lib); });
        menu.addAction("Rename", [this, item]() { tree->editItem(item); });
        menu.addSeparator();
        menu.addAction("Delete", [this, lib]() { emit deleteShaderLibraryRequested(lib); });
    }
    else if (item && item == librariesSection) {
        menu.addAction("New Shader Library",
                       [this]() { emit newShaderLibraryRequested(); });
    }
    else if (const QString id = assetFor(item); !id.isEmpty()) {
        QStringList ids = selectedAssetIds();
        if (!ids.contains(id))
            ids = {id};
        const QString kind = AssetStore::instance().info(id).kind;
        if (ids.size() == 1 && kind == QLatin1String("model"))
            menu.addAction("Show in 3D View", [this, id]() { emit useInSceneRequested(id); });
        if (ids.size() == 1 && kind == QLatin1String("environment"))
            menu.addAction("Use as Environment", [this, id]() { emit useInSceneRequested(id); });
        if (ids.size() == 1) {
            menu.addAction("Rename", [this, item]() {
                QSignalBlocker block(tree);
                item->setText(0, document->assetName(assetFor(item)));
                tree->editItem(item);
            });
            menu.addAction("Replace...", [this, id]() { emit replaceImageRequested(id); });
            menu.addAction("Show Usages", [this, id]() { emit revealUsagesRequested(id); });
            menu.addAction("Export File...", [this, id]() { emit exportImageRequested(id); });
            menu.addSeparator();
        }
        menu.addAction(ids.size() == 1 ? "Delete" : QString("Delete %1 Items").arg(ids.size()),
                       [this, ids]() { emit deleteImagesRequested(ids); });
    }
    else {
        menu.addAction("New Texture", [this]() { emit newTextureRequested(); });
        menu.addAction("Import...", [this]() { emit importImagesRequested({}); });
        menu.addAction("New Shader Library", [this]() { emit newShaderLibraryRequested(); });
        auto* unused = menu.addAction("Remove Unused Images",
                                      [this]() { emit removeUnusedRequested(); });
        unused->setEnabled(removeUnusedButton->isEnabled());
    }
    menu.exec(tree->viewport()->mapToGlobal(pos));
}

bool ProjectPanel::eventFilter(QObject* watched, QEvent* event)
{
    if (watched == tree && event->type() == QEvent::KeyPress) {
        auto* key = static_cast<QKeyEvent*>(event);
        if (key->key() == Qt::Key_Delete || key->key() == Qt::Key_Backspace) {
            auto* item = tree->currentItem();
            if (auto t = textureFor(item)) {
                if (canDelete(t))
                    emit deleteTextureRequested(t);
                return true;
            }
            if (const QString lib = libraryFor(item); !lib.isEmpty()) {
                emit deleteShaderLibraryRequested(lib);
                return true;
            }
            const QStringList ids = selectedAssetIds();
            if (!ids.isEmpty()) {
                emit deleteImagesRequested(ids);
                return true;
            }
        }
        if (key->key() == Qt::Key_Return || key->key() == Qt::Key_Enter) {
            if (auto t = textureFor(tree->currentItem())) {
                emit textureActivated(t);
                return true;
            }
            if (const QString lib = libraryFor(tree->currentItem()); !lib.isEmpty()) {
                emit shaderLibraryActivated(lib);
                return true;
            }
        }
    }
    return QWidget::eventFilter(watched, event);
}

void ProjectPanel::dragEnterEvent(QDragEnterEvent* event)
{
    if (event->mimeData()->hasUrls()) {
        for (const auto& url : event->mimeData()->urls()) {
            if (url.isLocalFile() && isImagePath(url.toLocalFile())) {
                event->acceptProposedAction();
                return;
            }
        }
    }
    event->ignore();
}

void ProjectPanel::dropEvent(QDropEvent* event)
{
    QStringList paths;
    for (const auto& url : event->mimeData()->urls())
        if (url.isLocalFile() && isImagePath(url.toLocalFile()))
            paths << url.toLocalFile();
    if (paths.isEmpty()) {
        event->ignore();
        return;
    }
    event->acceptProposedAction();
    emit importImagesRequested(paths);
}
